#include "stdafx.h"
#include "documentWorkspaceWidget.hpp"
#include "documentPanelBar.hpp"
#include "videoDocument.hpp"
#include "remoteDocument.hpp"
#include "remoteSaveIssues.hpp"
#include <fmwidgets/ConnectionChip.h>
#include "remoteSource.hpp"
#include "remoteWorkspaceState.hpp"
#include "archiveDraftDirectory.hpp"
#include "commonLibs/remote/storage/computers.hpp"
#include "UniqueLibs/remote/peer/ui/questions.hpp"
#include <QCheckBox>
#include "UniqueLibs/scratchSession.hpp"
#include <QTemporaryDir>
#include <fmstyle/Glyphs.h>
#include <fmstyle/StylePaint.h>
#include "startupTrace.hpp"
#include "hwpStartupTrace.hpp"
#include "documentWindowSize.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "imageAsync.hpp"
#include "documentFocusRestore.hpp"
#include "UniqueLibs/document/sqlite/sqliteFormat.hpp"
#include "documentProgressOverlay.hpp"
#include "loadingImageFrame.hpp"
#include "imageComposite.hpp"
#include "recentDocuments.hpp"
#include "recentDocumentsDialog.hpp"
#include "documentStartPage.hpp"
#include "documentRecentMenu.hpp"
#include "newDocumentChooser.hpp"
#include "newEpubDialog.hpp"
#include "newSqliteDialog.hpp"
#include "UniqueLibs/document/sqlite/sqliteKeyStore.hpp"
#include "epubRestoreConflictDialog.hpp"
#include "documentRecoveryMaintenance.hpp"
#include "saveLocation.hpp"
#include "viewerRecovery.hpp"
#include "recoveryManagerDialog.hpp"
#include "recoveryTextFiles.hpp"
#include "text/TextDocumentLoader.h"
#include "commonLibs/document/epub/epubDraftStore.hpp"
#include "commonLibs/document/epub/epubTemplate.hpp"
#include "commonLibs/Qt/windowGeometry.hpp"
#include <QMimeData>
#include <QCursor>
#include <QDeadlineTimer>
#include <QThread>
#include <QElapsedTimer>
#include <QLocale>
#include <QPainter>
#include <QSet>
#include <QStandardPaths>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QResizeEvent>
#include <QShowEvent>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <Psapi.h>
#include "../../commonLibs/Qt/sha256.hpp"
#include <QJsonDocument>
#include <QMap>
#include <QRegularExpression>
#include <atomic>
#include "documentViewPane.hpp"
#include "documentToolPanel.hpp"
#include "search/documentSearchPanel.hpp"
#include <fmdock/DockManager.h>
#include "imageFullscreen.hpp"
#include "imageReadingView.hpp"
#include "pdf/QPDFView.h"
#include "documentThemeAdapter.hpp"
#include "commonLibs/document/epub/epubAppearance.hpp"
#include "documentSettingsDialog.hpp"
#include <fmwidgets/Menu.h>
#include <fmwidgets/ToolTip.h>
#include <fmwidgets/WindowChrome.h>
#include "documentShortcutRouter.hpp"
#include "bookReader.hpp"
#include "epubProcessView.hpp"
#include "epubSourceEditor.hpp"
#include "markdownDocumentView.hpp"
#include "rstDocumentView.hpp"
#include "rstProjectDialogs.hpp"
#include "explorerPanel.hpp"
#include "explorerFileOps.hpp"
#include "workspace/workspacePaths.hpp"
#include "rst/sphinxScanner.hpp"
#include "commonLibs/document/documentFormatSupport.hpp"
#include <fmwidgets/Banner.h>
#include <QLineEdit>
#include <QScopeGuard>
#include <QScopedValueRollback>
#include "text/ScintillaQtDirectBackend.h"
#include <Scintilla.h>
#include "UniqueLibs/settings/appSettings.hpp"
#include "text/QTextView.h"
#include "text/WordMarks.h"
#include <QFileSystemWatcher>
#include <QLockFile>
#include <QInputMethod>
#include "UniqueLibs/qtDialogOutline.hpp"
#include <QProgressDialog>
#include <QTableWidget>
#include <QHeaderView>
#include <QDialogButtonBox>
#include <QDateTime>
#include <QDynamicPropertyChangeEvent>
#include "commonLibs/document/documentHostProtocol.hpp"
#include <QtConcurrent>
#include <QFutureWatcher>
#include <mutex>
#include <utility>
#include <QVBoxLayout>
#include <QMenuBar>
#include <QToolBar>
#include <QLabel>
#include <QFileDialog>
#include <QScreen>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryFile>
#include <QDir>
#include <QJsonArray>
#include <QUuid>
#include <QTimer>
#include <QShortcut>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QActionEvent>
#include <QMenu>
#include <QTreeView>
#include <QStackedWidget>
#include <QSplitter>
#include <QSignalBlocker>
#include <QInputDialog>
#include <QApplication>
#include <QIcon>
#include <QRegularExpression>
#include <QBuffer>
#include <QProcess>
#include <QWidgetAction>
#include <QClipboard>
#include <QGuiApplication>
#include <QToolButton>
#include <QImageReader>
#include <QActionGroup>
#include <QContextMenuEvent>
#include "capture/CaptureOverlay.h"
#include "core/PrintManager.h"
#include "core/AppSettings.h"
#include "core/ToolbarIcons.h"
#include "core/ThemeManager.h"
#include <fmstyle/ThemeManager.h>
#include "core/ExternalChangeWatcher.h"
void InitializePortedViewResources();
void PrepareDocumentTextRuntime(QWidget* Parent);

namespace hc::document
{
    namespace
    {
        QJsonObject Error(const QString& Code) { return {{"error", Code}}; }
        bool RetryConnection(const storage::Error &Failure)
        {
            return Failure.code_ == "link.failed" || Failure.code_ == "stream.stale" ||
                Failure.code_ == "broker.disconnected" || Failure.code_ == "link.timeout" || Failure.code_ == "peer.lost";
        }
        QString Message(const QString& Code)
        {
            if (Code == "document-video-limit") return QObject::tr("동영상이 임시 파일 크기 제한을 넘었습니다.");
            return hc::ui::DescribeDocumentError(Code).Summary();
        }
        // A documentViews value from the applied settings (no disk read), else the product default.
        QVariant PreferenceValue(const QJsonObject& Applied, const QString& Key)
        {
            const auto Value = hc::settings::UnifiedConfig::Value(Applied["documentViews"].toObject(), Key.split('/'));
            return Value.isUndefined() ? hc::defaults::edit::ViewValue(Key) : hc::settings::UnifiedConfig::Decode(Value);
        }
        QString Life(DocumentLifecycle Value)
        {
            switch (Value) { case DocumentLifecycle::Opening: return "opening"; case DocumentLifecycle::Ready: return "ready";
            case DocumentLifecycle::Failed: return "failed"; case DocumentLifecycle::Closed: return "closed"; }
            return {};
        }
        QString SaveState(DocumentSaveState Value)
        {
            switch (Value) { case DocumentSaveState::Idle: return "idle"; case DocumentSaveState::Saving: return "saving";
            case DocumentSaveState::Conflict: return "conflict"; case DocumentSaveState::Failed: return "failed"; case DocumentSaveState::Exporting: return "exporting"; }
            return {};
        }
        void OpenFileDialog(QFileDialog* Dialog)
        {
            Dialog->setAttribute(Qt::WA_DeleteOnClose);
            QObject::connect(Dialog,&QDialog::finished,Dialog,[Dialog] {
                // The host uses a manual event pump. Retire this dialog after
                // its completion callbacks, without flushing unrelated objects.
                QTimer::singleShot(0,Dialog,[Dialog] { delete Dialog; });
            });
            // A blocking dialog would stop the viewer host's pipe pump and
            // let the parent reap a healthy viewer while the user browses.
            Dialog->open();
        }
        void ChooseSavePath(QWidget* Parent,const QString& Current,const QString& ViewId,std::function<void(QString)> Completion)
        {
            // A text document whose start is .txt or .md offers that type first; other text keeps "all files".
            const auto TextSuffix=QFileInfo(Current).suffix().toLower();
            const auto TextFilters=TextSuffix=="txt"?QObject::tr("텍스트 문서 (*.txt);;Markdown (*.md *.markdown);;reStructuredText (*.rst *.rest);;모든 파일 (*.*)")
                :TextSuffix=="html"||TextSuffix=="htm"?QObject::tr("HTML (*.html *.htm);;텍스트 문서 (*.txt);;모든 파일 (*.*)")
                :TextSuffix=="md"||TextSuffix=="markdown"?QObject::tr("Markdown (*.md *.markdown);;reStructuredText (*.rst *.rest);;텍스트 문서 (*.txt);;모든 파일 (*.*)")
                :TextSuffix=="rst"||TextSuffix=="rest"?QObject::tr("reStructuredText (*.rst *.rest);;Markdown (*.md *.markdown);;텍스트 문서 (*.txt);;모든 파일 (*.*)"):QStringLiteral("Text files (*.*)");
            const auto Filters=ViewId=="image"?QStringLiteral("PNG (*.png);;JPEG (*.jpg *.jpeg);;BMP (*.bmp);;TIFF (*.tif *.tiff);;WebP (*.webp)")
                :ViewId=="pdf"?QStringLiteral("PDF (*.pdf)"):ViewId=="epub"?QStringLiteral("EPUB (*.epub)"):TextFilters;
            const auto Initial=ViewId=="epub"?QFileInfo(Current).dir().filePath(QFileInfo(Current).completeBaseName()+"-edited.epub"):Current;
            auto* Dialog=new QFileDialog(Parent,QObject::tr("다른 이름 저장"),Initial,Filters);Dialog->setAcceptMode(QFileDialog::AcceptSave);
            Dialog->setDefaultSuffix(ViewId=="image"?"png":ViewId=="pdf"?"pdf":QFileInfo(Current).suffix());
            QObject::connect(Dialog,&QFileDialog::filterSelected,Dialog,[Dialog](const QString& Filter){
                const auto Match=QRegularExpression("\\*\\.([a-z0-9]+)").match(Filter);if(Match.hasMatch())Dialog->setDefaultSuffix(Match.captured(1));
            });
            QObject::connect(Dialog,&QDialog::finished,Parent,[Dialog,Completion=std::move(Completion)](int Result){
                const auto Path=Result==QDialog::Accepted?Dialog->selectedFiles().value(0):QString{};
                // Re-enable save only after the old modal window is retired.
                // Otherwise a second shortcut can be swallowed by its teardown.
                QObject::connect(Dialog,&QObject::destroyed,Dialog->parent(),[Parent=Dialog->parent(),Completion,Path]{
                    QTimer::singleShot(0,Parent,[Completion,Path]{Completion(Path);});
                });
            });
            OpenFileDialog(Dialog);
        }
        bool StoreCopy(const QString& Path, const QByteArray& Bytes)
        {
            QSaveFile File(Path); File.setDirectWriteFallback(false);
            return File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size() && File.commit();
        }
        // The preserved text as UTF-8; a viewer's or broker's document as the bytes of its file.
        bool StoreRecovered(const QString& Path, const RecoverySnapshot& Record, const storage::OperationContext& Context)
        {
            QSaveFile File(Path); File.setDirectWriteFallback(false);
            bool Written = File.open(QIODevice::WriteOnly);
            const auto Append = [&](std::string_view Part) {
                Context.Advance();
                return Written = Written && !Context.stopToken_.stop_requested() && File.write(Part.data(), qint64(Part.size())) == qint64(Part.size());
            };
            if (!Record.native_) Append(Record.bytes_);
            else if (Record.text_) Record.native_->ForEach([&](std::string_view Part) { Append(Part); });
            else Written = Record.native_->ForEachSerialized(Append) && Written;
            return Written && File.commit();
        }
        // Fills the editor document with the recovered text. Input keeps the unchanged original's snapshot, against
        // which the recovered text is an unsaved change, but the view never shows that text: two copies would need
        // twice the memory.
        bool AttachRecoveredText(TextInput& Input, const TextSnapshot& Text, const storage::OperationContext& Context)
        {
            Input.parts_.reset(); Input.text_.clear(); Input.utf8_.clear(); Input.utf16Count_ = 0;
            Input.loaded_ = std::make_shared<hc::text::TextDocumentLoader>(0); Input.loaded_->Finish();
            auto Filled = std::make_shared<hc::text::TextDocumentLoader>(qint64(Text.Size()));
            bool Complete = true; qsizetype Units = 0;
            Text.ForEach([&](std::string_view Part) {
                Complete = Complete && !Context.stopToken_.stop_requested() && Filled->Append(Part);
                for (const unsigned char Byte : Part) Units += ((Byte & 0xc0) != 0x80) + (Byte >= 0xf0);
            });
            if (!Complete) return false;
            Filled->Finish(); Input.recovered_ = std::move(Filled); Input.recoveredUtf16Count_ = Units; return true;
        }

        QString CreateSqliteFile(const NewSqliteRequest& Request)
        {
            using namespace hc::sqlite;
            const auto& Path = Request.path_;
            if (!QFileInfo(Path).dir().exists()) return QObject::tr("저장 위치 폴더를 찾을 수 없습니다.");
            const auto Occupied = [&] {
                if (QFileInfo::exists(Path)) return QObject::tr("같은 이름의 파일이 이미 있습니다.");
                for (const auto Suffix : {"-journal", "-wal", "-shm"})
                    if (QFileInfo::exists(Path + QLatin1String(Suffix)))
                        return QObject::tr("같은 이름의 SQLite 보조 파일이 있습니다. 다른 이름을 지정하세요.");
                return QString{};
            };
            if (const auto Error = Occupied(); !Error.isEmpty()) return Error;

            QTemporaryFile Scratch(QDir::temp().filePath(QStringLiteral("hyper-sqlite-XXXXXX")));
            if (!Scratch.open()) return Scratch.errorString();
            Scratch.close();
            QString Error;
            auto Db = Connection::Open(Scratch.fileName(), {}, &Error);
            if (!Db) return Error;
            const bool Encrypted = !Request.key_.bytes_.isEmpty();
            if (Encrypted && !ApplyProtectedKey(*Db, Request.key_.bytes_, Request.key_.format_, &Error))
                return Error;
            // SQLite는 파일을 열기만 하면 0바이트로 둔다. VACUUM으로 빈 스키마의 첫 페이지를 쓴다.
            if (!Db->Exec(QStringLiteral("VACUUM"), &Error)) return Error;
            Db.reset();

            QFile File(Scratch.fileName());
            if (!File.open(QIODevice::ReadOnly)) return File.errorString();
            const auto Bytes = File.readAll();
            if (File.error() != QFileDevice::NoError) return File.errorString();
            if (InspectHeader(Bytes, Bytes.size()).kind_ != (Encrypted ? FileKind::SeeEncrypted : FileKind::Plain))
                return QObject::tr("생성한 데이터베이스의 헤더 또는 암호화 상태가 올바르지 않습니다.");
            if (const auto Problem = Occupied(); !Problem.isEmpty()) return Problem;
            auto Saved = SaveTextFile(Path, Bytes, storage::DestinationExpectation{}, {}, {}, false, true);
            if (!Saved.HasValue()) {
                if (const auto Problem = Occupied(); !Problem.isEmpty()) return Problem;
                return Message(QString::fromStdString(Saved.Failure().code_));
            }
            return {};
        }

        struct NewSqliteResult
        {
            QString error_;
            bool keySaved_ = true;
        };
        // 액션의 도구 막대 계열 그림 이름: documentIconName 속성, 없으면 objectName 표, 보기마다 이름이 다른 확대 · 축소 ·
        // 원래 크기(textView. · pdfView. · imageView. …)는 끝 이름으로.
        QString WorkspaceIconName(const QAction& Action)
        {
            static const QMap<QString, QString> Icons{
                {"newDocument", "new-file"}, {"openDocument", "open"}, {"saveDocument", "save"},
                {"saveDocumentAs", "save-as"}, {"reloadDocument", "refresh"},
                {"resolveDocumentConflict", "replace"}, {"closeDocument", "stop"}, {"cancelDocument", "stop"},
                {"printDocument", "print"}, {"previewDocument", "print-preview"}, {"captureScreen", "screen-capture"},
                {"editHwpDocument", "annotation-freetext"},
                {"undoDocument", "undo"}, {"redoDocument", "redo"}, {"documentPreferences", "toc-toggle"},
                {"workspaceDisplayOptions", "view-preview"},
                {"documentRecovery", "refresh"},
                {"tab.next", "chevron-right"}, {"tab.previous", "chevron-left"}, {"view.fullscreen", "fullscreen"},
                {"edit.cut", "cut"}, {"edit.copy", "copy"}, {"edit.paste", "paste"}, {"edit.selectAll", "select-all"},
                {"text.find", "search-next"}, {"text.findNext", "search-next"}, {"text.findPrev", "search-prev"},
                {"text.replace", "replace"}, {"text.goToLine", "toc-toggle"}, {"text.wordWrap", "word-wrap"}, {"text.minimap", "minimap"},
                {"text.occurrence", "annotation-highlight"}, {"text.markClearWord", "eraser"}, {"text.markClearAll", "eraser"},
                {"text.foldAll", "code-folding"}, {"text.unfoldAll", "code-folding"},
                // 시안 12차: 메뉴의 빈 아이콘 칸(명령 · 하위 메뉴 머리)을 같은 계열 그림으로 채운다
                {"workspace.close", "workspace-close"}, {"document.findInFiles", "find-in-files"},
                {"document.replaceInFiles", "replace-in-files"}, {"view.chromeReset", "reset"}, {"app.shortcuts", "keyboard"},
                {"edit.delete", "trash"}};
            if (const auto Named = Action.property("documentIconName").toString(); !Named.isEmpty()) return Named;
            if (const auto Found = Icons.constFind(Action.objectName()); Found != Icons.cend()) return Found.value();
            const auto Name = Action.objectName();
            if (Name.endsWith(QLatin1String(".zoomIn"))) return QStringLiteral("zoom-in");
            if (Name.endsWith(QLatin1String(".zoomOut"))) return QStringLiteral("zoom-out");
            if (Name.endsWith(QLatin1String(".zoomReset"))) return QStringLiteral("zoom-reset");
            return {};
        }
        void ApplyVideoTabFonts(QWidget* Docks, bool Playing)
        {
            if (!Docks || (!Playing && !Docks->property("hc.videoTabs").toBool())) return;
            Docks->setProperty("hc.videoTabs", Playing);
            QSet<QWidget*> Bars;
            for (auto* Label : Docks->findChildren<QWidget*>()) {
                if (!Label->property("fmDockTab").toBool()) continue;
                const auto Font = fm::style::pixelFont(Label->font(), Playing ? 15 : 12);
                if (Label->font() == Font) continue;
                Label->setFont(Font);
                Label->updateGeometry();
                Bars.insert(Label->parentWidget());
            }
            // DockTabBar lays out tabs manually on resize. Its private header is outside the public dock API.
            for (auto* Bar : std::as_const(Bars)) {
                QResizeEvent Resize(Bar->size(), Bar->size());
                QCoreApplication::sendEvent(Bar, &Resize);
            }
        }
        void RefreshWorkspaceIcons(QWidget& Workspace)
        {
            ThemeManager::instance().setTheme(fm::style::isDarkVariant(fm::style::ThemeManager::instance().effectiveVariant())
                ? ThemeManager::Dark : ThemeManager::Light);
            for (auto* Action : Workspace.findChildren<QAction*>()) {
                const auto Icon = WorkspaceIconName(*Action);
                if (Icon.isEmpty()) continue;
                Action->setIcon(ToolbarIcons::iconByName(Icon));
                // 체크 · 라디오 항목은 메뉴에서 그림을 비운다(시안 12차 — 상태 표시만). 도구 막대 그림은 그대로 둔다.
                Action->setIconVisibleInMenu(!Action->isCheckable());
            }
            for (auto* Explorer : Workspace.findChildren<ExplorerPanel*>()) Explorer->RefreshIcons();
        }
        // 메뉴가 열릴 때 그 항목에 같은 계열 그림을 단다(시안 12차). 보기 · 문서마다 나중에 만드는 항목(보기 › 확대 · 자동
        // 줄바꿈 · 코드 접기, 텍스트 › 언어 · 인코딩 · 들여쓰기 …)은 RefreshWorkspaceIcons 뒤에 생기므로 여기서 받는다.
        // 하위 메뉴는 부모가 열릴 때 같은 처리를 단다. 체크 · 라디오 항목은 비운다(상태 표시만 — 시안 SKIP).
        void AttachMenuIcons(QMenu* Menu)
        {
            if (!Menu || Menu->property("documentMenuIcons").toBool()) return;
            Menu->setProperty("documentMenuIcons", true);
            QObject::connect(Menu, &QMenu::aboutToShow, Menu, [Menu] {
                for (auto* Action : Menu->actions()) {
                    if (Action->isSeparator()) continue;
                    if (auto* Sub = Action->menu()) AttachMenuIcons(Sub);
                    // 테마를 바꿀 때 RefreshWorkspaceIcons 가 같은 액션에 그림을 다시 달아도 메뉴에는 보이지 않게
                    if (Action->isCheckable()) { Action->setIconVisibleInMenu(false); continue; }
                    const auto Name = WorkspaceIconName(*Action);
                    if (Name.isEmpty()) continue;
                    const auto Icon = ToolbarIcons::iconByName(Name);  // 테마별로 캐시 — 테마가 바뀌면 새 아이콘
                    if (Action->icon().cacheKey() != Icon.cacheKey()) Action->setIcon(Icon);
                    Action->setIconVisibleInMenu(true);
                }
            });
        }
        // 메뉴 막대에 붙는 메뉴(파일 · 편집 · 보기 · 도구와 보기가 바꿔 넣는 모드 메뉴)에 AttachMenuIcons 를 단다.
        class MenuIconHook final : public QObject
        {
        public:
            using QObject::QObject;
            bool eventFilter(QObject* Watched, QEvent* Event) override
            {
                if (Event->type() == QEvent::ActionAdded)
                    if (auto* Added = static_cast<QActionEvent*>(Event)->action(); Added && Added->menu()) AttachMenuIcons(Added->menu());
                return QObject::eventFilter(Watched, Event);
            }
        };
    }
    struct DocumentWorkspaceWidget::LocalSave
    {
        QString destination_;
        std::string content_;
        std::optional<TextSnapshot> textSnapshot_;
        std::uint64_t revision_ = 0;
        DocumentEncoder encoder_;
        bool original_ = false, overwrite_ = false;
    };
    struct DocumentWorkspaceWidget::Tab
    {
        // 중앙 영역의 문서 도크(내용 = pane_)와 ‘옆에 미리보기 열기’로 연 미리보기 도크.
        fm::dock::DockWidget* dock_ = nullptr;
        QPointer<fm::dock::DockWidget> previewDock_;
        // 도구 창에 넘긴 이 문서의 칸.
        QList<DocumentToolPanelItem> toolPanels_;
        QString id_ = QUuid::createUuid().toString(QUuid::Id128), path_, error_;
        QString sourceToken_, pendingToken_, recoveredName_, temporarySource_, displayName_;
        viewerRecovery::Session viewer_;
        // "새 문서 N" / "새 이미지 N" while the document has no file of its own; 0 otherwise.
        int untitledNumber_ = 0;
        bool untitledImage_ = false;
        // Where Save As of a recovered copy starts (the original it came from), when known.
        QString suggestedSavePath_;
        // A line to go to once the document has loaded (opened from another document's outline, diagnostics or preview).
        int openLine_ = 0;
        // HotExit PDF restore: the original's SHA-256 at close, and the view position to reapply once loaded.
        QString recoveryBaseline_;
        QJsonObject restorePosition_;
        QString readingPath_,readingEntry_, recoveryNotice_;
        std::optional<ImageNavigation> navigationAfterSave_;
        QString archiveNavigationToken_, navigationSourceToken_;
        QJsonObject archiveImageStep_;
        QByteArray pendingHash_;
        bool largeTextConfirmed_ = false;
        // The user chose to edit lines that otherwise open in read-only parts.
        bool longLinesConfirmed_ = false;
        QPointer<QDialog> largeTextPrompt_;
        sqlite::ProtectedKey newSqliteKey_;
        std::shared_ptr<LocalSave> activeSave_, queuedSave_;
        bool composingSave_ = false;
        std::uint64_t checkpointedRevision_ = std::numeric_limits<std::uint64_t>::max();
        std::shared_ptr<DocumentSession> session_ = std::make_shared<DocumentSession>(id_.toStdString());
        // Encoding verdict of the bytes the session holds. Updated only together with
        // the session text, never by a serialization that was rejected.
        std::optional<storage::Error> serializationError_;

        bool comparingText_ = false;
        std::optional<SaveTicket> pending_;
        TextInput input_; QJsonObject readPrefix_, videoHandoff_;
        // 압축 파일이나 커밋 폴더에서 임시 폴더에 꺼내 연 사본. path_는 사용자의 파일이 아니다.
        bool temporary_ = false;
        std::shared_ptr<RemoteDocument> remote_;
        std::optional<TextSnapshot> remoteBase_;
        std::optional<storage::EntrySnapshot> overwriteRevision_;
        QPointer<QFrame> reconnect_;
        bool retryingSave_ = false;
        // "다른 인코딩으로 다시 읽기": later reloads of this tab decode with it too.
        QString encodingOverride_;
        // The running read or write shown by the progress overlay; kind_ None when idle.
        DocumentProgress progress_;
        bool everReady_ = false;
        // State recorded with a recent item, applied once when the tab is first ready.
        std::optional<RecentDocument> restore_;
        QPointer<DocumentViewPane> pane_;
        QPointer<QMessageBox> externalPrompt_;

        std::shared_ptr<std::stop_source> cancellation_ = std::make_shared<std::stop_source>();
        bool loading_ = true, saving_ = false, hostSlot_ = false, broker_ = false;
        bool editorAfterSave_ = false;
        bool navigating_ = false, closeRequested_ = false, choosingSavePath_ = false;
        bool archivePending_ = false, archiveUpdating_ = false, archiveDiscard_ = false;
        QString archiveDraft_;
        bool reloadAfterClose_ = false;
        bool originalAuthority_ = false, originalSave_ = true, closed_ = false, checkpointing_ = false, closeAfterSave_ = false, recovered_ = false;
        std::optional<RecoverySnapshot> checkpointReceipt_;
        // The file this text was read from, for records written before the text's base file exists.
        std::optional<RecoveryOriginal> recoveryOriginal_;
        std::shared_ptr<RecoveryTextState> recoveryText_ = std::make_shared<RecoveryTextState>();
        bool completingRecovery_ = false;
        // Pauses that grow while writing fails. The status bar says meanwhile that recovery is off.
        struct RecoveryRetry
        {
            int delayMs_ = 0;
            QDeadlineTimer next_;
            bool Failing() const { return delayMs_ > 0; }
            bool Due() const { return !Failing() || next_.hasExpired(); }
            void Record(bool Written)
            {
                const auto& Limits = RecoveryTextLimits::Current();
                delayMs_ = Written ? 0 : Failing() ? qMin(delayMs_ * 2, Limits.retryLastMs_) : Limits.retryFirstMs_;
                if (!Written) next_ = QDeadlineTimer(delayMs_);
            }
        };
        RecoveryRetry recordRetry_, baseRetry_;
        bool RecoveryOff() const { return Dirty() && (recordRetry_.Failing() || baseRetry_.Failing()); }
        std::optional<TextRecoveryState> cleanRestoreState_;
        bool hotExitRestore_ = false;
        QJsonObject preparation_, loadingImage_;
        QByteArray pendingBytes_;
        quint64 pendingSize() const {
            return pending_ && pending_->textSnapshot_ ? pending_->textSnapshot_->SerializedSize() : quint64(pendingBytes_.size());
        }
        // 권 이동은 새 파일을 읽을 뿐 원본을 덮어쓸 권한은 얻지 않는다.
        bool IsLocalVolume() const {
            return input_.book_ && !path_.isEmpty() && readingPath_ == path_ && !hostSlot_ && !broker_ && sourceToken_.isEmpty();
        }
        bool Dirty() const { return session_->Snapshot().dirty_; }
        // Why the host may not close this document now, or empty.
        QString CloseError(bool Discard = false) const
        {
            if (choosingSavePath_ || saving_ || composingSave_ || comparingText_ || !pendingToken_.isEmpty() || checkpointing_) return QStringLiteral("document-close-busy");
            return (Dirty() || archivePending_) && !Discard ? QStringLiteral("document-close-dirty") : QString{};
        }
        std::uint64_t Revision() const { return session_->Snapshot().revision_; }
    };
    DocumentWorkspaceWidget::DocumentWorkspaceWidget(QString RecoveryRoot, bool Hosted, QWidget* Parent, bool QuickPreview)
        : QWidget(Parent), recoveryRoot_(std::move(RecoveryRoot)),
          workspaceId_(QUuid::createUuid().toString(QUuid::Id128)), hosted_(Hosted), workspace_(Hosted?0:16)
    {
        hc::document::startup::Scope BuildTrace("editor.shellControls");
        if (QuickPreview) setProperty("hc.quickPreview", true);
        if (Hosted) { DocumentThemeAdapter::InstallLocal(*this); QImageReader::setAllocationLimit(0); }
        else DocumentThemeAdapter::Install(*qApp);
        InitializePortedViewResources();
        setWindowIcon(QIcon(Hosted ? ":/icons/app/hyperviewer.svg" : ":/icons/app/hypereditor.svg"));
        recovery_ = std::make_shared<DocumentRecoveryStore>(recoveryRoot_);
        // A legacy hosted viewer publishes no session, but its lock still marks the snapshots it writes as in use
        // for the recovery list and the retention clean-up of other processes sharing the folder.
        if (QDir().mkpath(recoveryRoot_ + "/sessions")) {
            hotExitLock_ = std::make_shared<QLockFile>(recovery_->SessionLockPath(workspaceId_));
            hotExitLock_->setStaleLockTime(0);
            if (!hotExitLock_->tryLock()) hotExitLock_.reset();
        }
        setObjectName("documentWorkspace"); setWindowTitle(Hosted ? "HyperViewer" : "HyperEditor"); resize(hc::defaults::edit::WindowSize);
        auto* Layout = new QVBoxLayout(this); Layout->setContentsMargins(0, 0, 0, 0); Layout->setSpacing(0);
        hc::document::startup::Scope BasicTrace("editor.basicWidgets");
        menu_ = new QMenuBar(this); toolbar_ = new QToolBar(tr("공통 도구모음"), this);
        menu_->installEventFilter(new MenuIconHook(menu_));
        menu_->setObjectName("mainMenu"); toolbar_->setObjectName("mainToolbar");
        toolbar_->setToolButtonStyle(Qt::ToolButtonIconOnly); toolbar_->setIconSize(QSize(16, 16));  // 시안: 32 단추 안 16 그림
        buildDocks();
        BasicTrace.End();
        // The standalone editor uses the product title bar; a hosted viewer keeps its host's frame.
        if (!Hosted && !Parent) {
            // WindowChrome keeps the left, right and bottom resize borders outside the client area, where
            // native editor and foreign preview HWNDs cannot take the hit test, so the content reaches the edges.
            hc::document::startup::Scope ChromeTrace("editor.titleChrome");
            auto* Chrome = new fm::ui::WindowChrome(this, this); Chrome->setObjectName("documentWindowChrome"); Layout->addWidget(Chrome);
        }
        // One measured status row owns the active view fields and session state.
        auto* StatusRow = new QWidget(this); StatusRow->setObjectName("documentStatusRow"); auto* StatusLayout = new QHBoxLayout(StatusRow); StatusLayout->setContentsMargins(0, 0, 8, 0); StatusLayout->setSpacing(0);
        statusSlot_ = new QWidget(StatusRow); statusSlot_->setObjectName("documentStatusSlot"); auto* SlotLayout = new QHBoxLayout(statusSlot_);
        // 종이색은 상태 표시줄 24 를 그대로(Carbon 시안 .sbar — 위아래 여백 없음), 다른 디자인은 위아래 2
        const auto PlaceStatus = [SlotLayout, StatusRow] { SlotLayout->setContentsMargins(8, fm::style::themeColorsFor(StatusRow).isPaperFluent() ? 0 : 2, 0, fm::style::themeColorsFor(StatusRow).isPaperFluent() ? 0 : 2); };
        PlaceStatus(); connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, StatusRow, PlaceStatus);
        StatusLayout->addWidget(statusSlot_, 1);
        statusBar_ = new DocumentStatusBar(statusSlot_); SlotLayout->addWidget(statusBar_);
        statusBar_->activated_ = [this](const QString& Id) {
            if (auto Tab = active()) {
                if (Id == "compareSessionOriginal") compareSessionOriginal(Tab);
                else Tab->pane_->RunStatusCommand(Id);
            }
        };
        statusBar_->pickerRequested_ = [this](const QString& Id, QWidget* Anchor) { if(auto Tab=active();Tab&&!Tab->loading_)Tab->pane_->OpenStatusPicker(Id,Anchor); };
        statusBar_->returnFocus_ = [this] { if(auto Tab=active())Tab->pane_->Focus(); };
        progressOverlay_ = new DocumentProgressOverlay(statusBar_); progressOverlay_->setObjectName("documentProgress");
        statusBar_->WatchProgress(progressOverlay_);
        connect(progressOverlay_, &DocumentProgressOverlay::CancelRequested, this, [this](const QString& Token) {
            auto Tab = active(); if (!Tab || Tab->progress_.token_ != Token) return;
            progressOverlay_->SetCancelling(Token);
            if (Tab->progress_.kind_ == DocumentProgress::Kind::Export) { Tab->pane_->CancelImageExport(); return; }
            if (auto* Cancel = findChild<QAction*>("cancelDocument")) Cancel->trigger();
        });
        connect(progressOverlay_, &DocumentProgressOverlay::DetailRequested, this, [this](const QString& Detail) {
            auto* Box = new hc::ui::MessageDialog(QMessageBox::Warning, tr("작업 실패"), Detail, QMessageBox::Close, this);
            Box->setAttribute(Qt::WA_DeleteOnClose); Box->setModal(false); Box->show();
        });
        statusRefresh_ = new QTimer(this);
        statusRefresh_->setObjectName("documentStatusRefresh");
        statusRefresh_->setSingleShot(true);
        statusRefresh_->setInterval(50);
        connect(statusRefresh_, &QTimer::timeout, this, [this] {
            if (std::exchange(fullStatusRefresh_, false)) update();
            else { refreshStatusFields(); emit StateChanged(); }
            tryFinishClose();
        });

        Layout->addWidget(menu_); Layout->addWidget(toolbar_); Layout->addWidget(docks_, 1); Layout->addWidget(StatusRow);
        chrome_ = new WorkspaceChromeController(menu_, toolbar_, this);
        chrome_->SetStatusWidget(StatusRow);
        chrome_->SetToolbarRowProvider([this](bool Visible) { toolbarVisible_ = Visible; syncToolbarRow(); });
        BuildTrace.End(); hc::document::startup::Scope ActionsTrace("editor.actions");
        // Actions are workspace children; buildMenus() arranges them per the chrome design (prototype spec.js).
        auto Add = [&](const QString& Label, const char* Id, auto Callback) {
            auto* Action = new QAction(Label, this); Action->setObjectName(Id); addAction(Action);
            connect(Action, &QAction::triggered, this, Callback); return Action;
        };
        Add(tr("새 문서…"), "newDocument", [this] { requestNewDocument(nullptr); });
        Add(tr("새 텍스트 문서"), "file.newText", [this] { newDocument(NewDocumentKind::Text); });
        Add(tr("새 Markdown 문서"), "file.newMarkdown", [this] { newDocument(NewDocumentKind::Markdown); });
        Add(tr("새 reStructuredText 문서"), "file.newRst", [this] { newDocument(NewDocumentKind::Rst); });
        Add(tr("새 Sphinx 프로젝트…"), "file.newSphinxProject", [this] { newDocument(NewDocumentKind::SphinxProject); });
        Add(tr("새 EPUB 책…"), "file.newEpub", [this] { newDocument(NewDocumentKind::Epub); });
        Add(tr("새 이미지…"), "file.newImage", [this] { requestNewDocument(nullptr, true); });
        Add(tr("열기…"), "openDocument", [this] {
            auto* Dialog = new QFileDialog(this, tr("문서 열기"), activeDocumentFolder());
            Dialog->setFileMode(QFileDialog::ExistingFiles);
            connect(Dialog, &QFileDialog::filesSelected, this, [this](const QStringList& Paths) {
                QStringList Rejected;
                for (const auto& Path : Paths)
                    if (openByUser(Path).contains("error")) Rejected.append(Path);
                ShowShellError(Rejected.isEmpty() ? QString{} : tr("문서 한도 때문에 열지 못한 파일: %1").arg(Rejected.join(", ")));
            });
            OpenFileDialog(Dialog);
        });
        Add(tr("저장"), "saveDocument", [this] {
            auto Tab = active(); if (!Tab) return;
            if (Tab->choosingSavePath_) return;
            // SQLite: 저장은 커밋(설계 4.5 · 6.2). 문서 바이트를 쓰지 않는다.
            if (Tab->pane_->IsSqlite()) { if (!Tab->loading_) Tab->pane_->CommitSqlite(); update(); return; }
            if(Tab->activeSave_){save(Tab,Tab->activeSave_->destination_,Tab->activeSave_->overwrite_,Tab->activeSave_->original_ && Tab->pane_->CanEditEpub());return;}
            if (Tab->broker_) prepareSaveAsync(Tab);
            else if (Tab->originalSave_) save(Tab, Tab->path_, false, Tab->pane_->CanEditEpub());
            else {
                Tab->choosingSavePath_ = true;
                ChooseSavePath(this,saveAsStart(*Tab),Tab->pane_->ViewId(),[this,Tab](const QString& Path) {
                    Tab->choosingSavePath_ = false;
                    if (Tab->closed_) return;
                    if (!Path.isEmpty()) save(Tab, Path, true);
                    else { Tab->closeRequested_ = Tab->closeAfterSave_ = false; Tab->navigationAfterSave_.reset(); closingWorkspace_ = false; }
                });
            }
        });
        Add(tr("다른 이름으로 저장…"), "saveDocumentAs", [this] {
            auto Tab = active(); if (!Tab) return;
            if (Tab->choosingSavePath_ || Tab->saving_) return;
            Tab->choosingSavePath_ = true;
            ChooseSavePath(this,saveAsStart(*Tab),Tab->pane_->ViewId(),[this,Tab](const QString& Path) {
                Tab->choosingSavePath_ = false;
                // Lossy formats ask for the quality after the path (plan 8.4, D7); cancel keeps the document as is.
                const auto Suffix = QFileInfo(Path).suffix().toLower();
                if (!Tab->closed_ && !Path.isEmpty() && Tab->pane_->ViewId() == "image" && QStringList{"jpg", "jpeg", "webp"}.contains(Suffix)) {
                    bool Accepted = false;
                    const int Quality = hc::ui::InputDialog::getInt(this, tr("이미지 품질"), tr("품질 (1–100)"), 95, 1, 100, 1, &Accepted);
                    if (!Accepted) { Tab->closeRequested_ = Tab->closeAfterSave_ = false; closingWorkspace_ = false; return; }
                    Tab->pane_->Execute({{"action", "image.exportQuality"}, {"quality", Quality}});
                }
                if (!Tab->closed_ && !Path.isEmpty()) save(Tab, Path, true);
                else if (!Tab->closed_) { Tab->closeRequested_ = Tab->closeAfterSave_ = false; closingWorkspace_ = false; }
            });
        });
        Add(tr("다시 읽기"), "reloadDocument", [this] {
            auto Tab = active(); if (!Tab) return;
            // SQLite: 연 데이터베이스는 스키마 · 열린 표 · 행 수만 다시 읽는다(쿼리 탭은 둔다). 열지 못한 문서는 다시 연다.
            if (Tab->pane_->IsSqlite() && !Tab->loading_ && Tab->pane_->RefreshSqlite()) return;
            if (Tab->Dirty() && hc::ui::MessageDialog::question(this, tr("다시 읽기"), tr("편집 내용을 폐기하고 원본을 다시 읽으시겠습니까?"),
                QMessageBox::Discard | QMessageBox::Cancel) != QMessageBox::Discard) return;
            load(Tab, true);
        });
        Add(tr("저장 충돌 처리…"), "resolveDocumentConflict", [this] {
            auto Tab = active(); if (!Tab) return;
            hc::ui::MessageDialog Dialog(QMessageBox::Warning, tr("원본 변경"), tr("원본이 변경되었습니다. 처리 방법을 선택하십시오."), QMessageBox::Cancel, this);
            auto* Overwrite = Dialog.addButton(tr("현재 내용으로 덮어쓰기"), QMessageBox::AcceptRole);
            auto* Reload = Dialog.addButton(tr("편집 폐기 후 다시 읽기"), QMessageBox::DestructiveRole);
            auto* SaveAs = Dialog.addButton(tr("다른 이름 저장"), QMessageBox::ActionRole);
            Dialog.exec();
            if (Dialog.clickedButton() == Overwrite) save(Tab, Tab->path_, true, Tab->pane_->CanEditEpub());
            else if (Dialog.clickedButton() == Reload) load(Tab, true);
            else if (Dialog.clickedButton() == SaveAs) findChild<QAction*>("saveDocumentAs")->trigger();
        });
        Add(tr("닫기"), "closeDocument", [this] {
            auto Tab = active(); if (Tab) closeTab(int(std::distance(documents_.begin(), std::find(documents_.begin(), documents_.end(), Tab))));
        });
        Add(tr("작업 취소"), "cancelDocument", [this] {
            if (hotExitClosing_) { cancelHotExitClose(); return; }
            if (auto Tab = active()) { Tab->session_->Cancel(); Tab->cancellation_->request_stop();if (Tab->largeTextPrompt_) QMetaObject::invokeMethod(Tab->largeTextPrompt_.data(), &QDialog::reject, Qt::QueuedConnection);Tab->queuedSave_.reset();Tab->composingSave_=false;Tab->pane_->Cancel(); }
        });
        Add(tr("인쇄…"), "printDocument",[this]{if(auto Tab=active())Tab->pane_->Execute({{"action","print"}});});
        auto* EditHwp=Add(tr("편집"), "editHwpDocument",[this]{editHwp(active());});
        EditHwp->setVisible(false);EditHwp->setToolTip(tr("HyperEditor에서 문서 편집"));
        Add(tr("인쇄 미리보기"), "previewDocument",[this]{if(auto Tab=active())Tab->pane_->Execute({{"action","printPreview"}});});
        Add(tr("화면 캡처"), "captureScreen",[this]{
            if(clipboardBroker_)return;const auto Captured=Capture::CaptureOverlay::run(this);if(!Captured.accepted||Captured.image.isNull())return;
            QDir().mkpath(recoveryRoot_);const auto Path=recoveryRoot_+"/capture-"+QUuid::createUuid().toString(QUuid::Id128)+".png";
            QByteArray Bytes;QBuffer Buffer(&Bytes);Buffer.open(QIODevice::WriteOnly);
            if(!Captured.image.save(&Buffer,"PNG")||!StoreCopy(Path,Bytes)){ShowShellError(tr("캡처 사본을 만들지 못했습니다."));return;}
            open(Path, false, {}, false, {}, {}, {}, UntitledKind::Image);
        });
        for (const auto& Command : DocumentShortcutRegistry::Commands()) if (Command.id_ == "document.findInFiles" || Command.id_ == "document.replaceInFiles") {
            auto* Action = new QAction(Command.label_ + QStringLiteral("…"), this); Action->setObjectName(Command.id_); addAction(Action);
            connect(Action, &QAction::triggered, this, [this, Replace = Command.id_ == "document.replaceInFiles"] { openSearch(Replace); });
        }
        for (const auto& Item : {std::pair{tr("실행 취소"), QKeySequence::Undo}, std::pair{tr("다시 실행"), QKeySequence::Redo}}) {
            auto* Action = new QAction(Item.first, this); addAction(Action);
            Action->setObjectName(Item.second == QKeySequence::Undo ? "undoDocument" : "redoDocument");
            connect(Action, &QAction::triggered, this, [this, Key = Item.second] {
                if (auto Tab = active()) { if (Key == QKeySequence::Undo) Tab->pane_->Undo(); else Tab->pane_->Redo(); }
            });
        }
        auto* Fullscreen=new ImageFullscreen(this,[this]()->ImageReadingView*{const auto Tab=active();return Tab?Tab->pane_->findChild<ImageReadingView*>():nullptr;},[this](int Direction){if(auto Tab=active())if(auto* Action=Tab->pane_->findChild<QAction*>(Direction>0?"image.next":"image.previous"))Action->trigger();});Fullscreen->setObjectName("imageFullscreen");
        connect(Fullscreen, &ImageFullscreen::HostRequested, this, &DocumentWorkspaceWidget::requestHostFullscreen);
        Fullscreen->SetSurface([this] { return fullscreenSurface(); });
        Fullscreen->SetCaption([this] { const auto Tab = active(); return Tab && !Tab->loading_ ? Tab->pane_->ImageCaption(qint64(Tab->input_.source_.size_)) : QString(); });
        connect(Fullscreen, &ImageFullscreen::ActiveChanged, chrome_, &WorkspaceChromeController::SetSuppressed);
        connect(Fullscreen, &ImageFullscreen::ActiveChanged, this, [this](bool Active) {
            readingFullscreenDocks_ = Active;
            docks_->expandAutoHide(nullptr);
            for (auto* Pdf : findChildren<QPDFView*>()) Pdf->SetFullscreen(Active);
            for (const auto& Item : documents_) if (Item->pane_) Item->pane_->SetImageFullscreen(Active);
            if (Active) refreshReadingFullscreenDocks();
            else { restoreReadingFullscreenDocks(); if (inHostPreview()) syncPreviewTools(); }
        });
        // F11 leaves the current presentation or enters the active view's fullscreen.
        auto* FullscreenAction=new QAction(tr("전체 화면"),this);FullscreenAction->setObjectName("view.fullscreen");addAction(FullscreenAction);
        FullscreenAction->setProperty("documentIconName","fullscreen");
        connect(FullscreenAction,&QAction::triggered,this,[this,Fullscreen]{
            if(inHostPreview()){requestHostFullscreen(!hostFullscreen_);return;}
            const auto Tab=active();
            const auto View = Tab ? Tab->pane_->ViewId() : QString{};
            if(Fullscreen->Active())Fullscreen->Leave();
            else if(epubFullscreen_ || (Tab && Tab->pane_->IsEpub()))toggleEpubFullscreen();
            else if(previewFullscreen_ || (Tab && Tab->pane_->HasPreview()))togglePreviewFullscreen();
            else if(View == "image" || View == "pdf")Fullscreen->Enter(View == "image");
            else if(auto* Window=window())Window->isFullScreen()?Window->showNormal():Window->showFullScreen();
        });
        auto* Preferences = new QAction(tr("설정…"), this);
        Preferences->setObjectName("documentPreferences"); addAction(Preferences);
        connect(Preferences, &QAction::triggered, this, &DocumentWorkspaceWidget::showPreferences);
        // Ctrl+Shift+M is the way back when the main menu is hidden.
        auto* Options = new QAction(tr("주 메뉴"), this); Options->setObjectName("workspaceDisplayOptions"); Options->setCheckable(true);
        addAction(Options);
        connect(Options, &QAction::triggered, this, [this] { setChromePart(WorkspaceChromeController::Part::Menu, !chrome_->MenuVisible()); });
        // The workspace itself has no context menu; surfaces install their own (no fall-through to every action).
        setContextMenuPolicy(Qt::DefaultContextMenu);
        auto* Restore = new QAction(tr("복구 목록…"), this); addAction(Restore);
        auto* EpubRestore=new QAction(tr("EPUB 편집 초안 복구…"),this);EpubRestore->setObjectName("epubDraftRecovery");EpubRestore->setProperty("documentIconName","refresh");addAction(EpubRestore);
        connect(EpubRestore,&QAction::triggered,this,[this]{ShowRecoveryManager("epub");});
        auto* EpubReopen=new QAction(tr("저장본 다시 열기"),this);EpubReopen->setObjectName("epubReopenDocument");EpubReopen->setProperty("documentIconName","open");addAction(EpubReopen);
        connect(EpubReopen,&QAction::triggered,this,[this]{if(auto Tab=active())if(auto* Reopen=Tab->pane_->Part<QAction>("epubReopen"))Reopen->trigger();});
        Restore->setObjectName("documentRecovery");
        connect(Restore, &QAction::triggered, this, [this] { ShowRecoveryManager(); });
        for (const auto& Item : {std::pair{QString("tab.next"), 1}, std::pair{QString("tab.previous"), -1}}) {
            auto* Action = new QAction(Item.second == 1 ? tr("다음 탭") : tr("이전 탭"), this); Action->setObjectName(Item.first); addAction(Action);
            connect(Action, &QAction::triggered, this, [this, Step = Item.second] {
                // 포커스 문서가 든 묶음 안에서 돈다.
                auto Tab = active(); auto* Area = Tab ? Tab->dock_->dockArea() : nullptr;
                if (!tabbed_ || !Area) return;
                QList<fm::dock::DockWidget*> Open; for (auto* Dock : Area->openDockWidgets()) if (tabOf(Dock) && Dock == tabOf(Dock)->dock_) Open.append(Dock);
                const auto Count = Open.size(); if (Count < 2) return;
                releaseFocusFrom(Tab);
                const auto Next = tabOf(Open[(Open.indexOf(Tab->dock_) + Step + Count) % Count]);
                activate(Next); Next->pane_->Focus();
                focusReleased_ = false;
            });
        }
        // 옆에 미리보기 열기(Markdown · reST): 미리보기만 따로 문서 탭으로 열어 옆 묶음에 둔다.
        auto* Beside = new QAction(tr("옆에 미리보기 열기"), this); Beside->setObjectName("view.previewBeside"); addAction(Beside);
        Beside->setProperty("documentIconName", "view-split");
        connect(Beside, &QAction::triggered, this, [this] { if (auto Tab = active()) openPreviewBeside(Tab->id_); });
        auto* EpubMenu=new QMenu(tr("EPUB"),this);EpubMenu->setObjectName("epubCommands");
        EpubMenu->menuAction()->setProperty("documentIconName","toc-toggle");
        for(const auto& Command:DocumentShortcutRegistry::Commands())if(Command.scope_=="epub") {
            auto* Action=EpubMenu->addAction(Command.label_);Action->setObjectName(Command.id_);addAction(Action);
            Action->setProperty("documentIconName",Command.id_.endsWith("next")?"chevron-right":Command.id_.endsWith("previous")?"chevron-left":"toc-toggle");
            connect(Action,&QAction::triggered,this,[this,Id=Command.id_]{if(auto Tab=active();Tab && Tab->pane_->IsEpub() && !Tab->pane_->IsEpubEditing())Tab->pane_->Execute({{"action","epub.reader."+Id.mid(5)}});});
        }
        for (const auto& Command : DocumentShortcutRegistry::Commands()) {
            if (!Command.id_.startsWith("text.") && !QStringList{"edit.cut", "edit.copy", "edit.paste", "edit.selectAll"}.contains(Command.id_)) continue;
            // Menu labels follow the chrome design; dialogs get an ellipsis.
            static const QMap<QString, QString> MenuLabels{{"text.find", tr("찾기…")}, {"text.replace", tr("바꾸기…")}, {"text.goToLine", tr("줄로 이동…")}};
            auto* Action = new QAction(MenuLabels.value(Command.id_, Command.label_), this); Action->setObjectName(Command.id_); addAction(Action);
            connect(Action, &QAction::triggered, this, [this, Id = Command.id_] {
                auto Tab = active(); if (!Tab || Tab->loading_) return;
                if(auto* Markdown=Tab->pane_->findChild<MarkdownDocumentView*>();Markdown&&Markdown->RunPreviewCommand(Id))return;
                if(auto* Rst=Tab->pane_->findChild<RstDocumentView*>();Rst&&Rst->RunPreviewCommand(Id))return;
                auto* Text = Tab->pane_->findChild<QTextView*>();
                // Copy and select-all also apply to PDF selections, images and process views.
                if (!Text || (Tab->pane_->ViewId() != "text" && !Tab->pane_->IsEpubEditing())) { Tab->pane_->RunViewCommand(Id); return; }
                if (Id == "text.wordWrap") { Text->setWordWrap(!Text->isWordWrapEnabled()); return; }
                if (Id == "text.foldAll" || Id == "text.unfoldAll") { Text->FoldAll(Id == "text.foldAll"); return; }
                if (Id.startsWith("text.")) { if (auto* Local = Text->findChild<QAction*>(Id)) Local->trigger(); return; }
                if (Id == "edit.selectAll") { Handle({{"action", "selectAll"}, {"documentId", Tab->id_}}); return; }
                const auto Mode = Id.mid(5);
                if (Mode != "copy" && Text->isReadOnly()) return;
                if (clipboardBroker_) { clipboard(Tab, Mode); return; }
                auto* Backend = static_cast<ScintillaQtDirectBackend*>(Text->Backend());
                Backend->Send(Mode == "copy" ? SCI_COPY : Mode == "cut" ? SCI_CUT : SCI_PASTE);
            });
        }
        // Del is native in the editor; the menu item only mirrors it (no window shortcut that would steal Del from trees).
        auto* Delete = new QAction(tr("삭제") + QStringLiteral("\tDel"), this); Delete->setObjectName("edit.delete"); addAction(Delete);
        connect(Delete, &QAction::triggered, this, [this] {
            auto Tab = active(); if (!Tab || Tab->loading_) return;
            auto* Text = Tab->pane_->findChild<QTextView*>(); if (!Text || Text->isReadOnly()) return;
            static_cast<ScintillaQtDirectBackend*>(Text->Backend())->Send(SCI_CLEAR);
        });
        for (const auto& Item : {std::pair{QString("epub.switchEdit"), QString("epubEdit")}, std::pair{QString("epub.switchRead"), QString("epubRead")}}) {
            auto* Action = new QAction(Item.second == "epubEdit" ? tr("편집 모드로 전환") : tr("읽기 모드로 전환"), this);
            Action->setObjectName(Item.first); Action->setProperty("documentIconName", Item.second == "epubEdit" ? "annotation-freetext" : "toc-toggle"); addAction(Action);
            connect(Action, &QAction::triggered, this, [this, Target = Item.second] {
                if (auto Tab = active()) if (auto* Mode = Tab->pane_->Part<QAction>(Target)) if (Mode->isEnabled()) Mode->trigger();
            });
        }
        // 탐색기 · 워크스페이스 명령(폴더 열기 · 워크스페이스 닫기 · 탐색기로 이동 · explorer.*).
        connectExplorer();
        auto* Recovery = new QTimer(this); Recovery->setInterval(500);
        connect(Recovery, &QTimer::timeout, this, &DocumentWorkspaceWidget::Checkpoint); Recovery->start();
        const QMap<QString, QString> Commands{{"newDocument", "file.new"}, {"undoDocument", "edit.undo"}, {"redoDocument", "edit.redo"}, {"openDocument", "file.openWorkspace"}, {"saveDocument", "file.save"},
            {"saveDocumentAs", "file.saveAs"}, {"closeDocument", "tab.close"}, {"reloadDocument", "file.reload"},
            {"printDocument", "file.print"}, {"previewDocument", "file.printPreview"}, {"cancelDocument", "file.cancel"},
            {"captureScreen", "capture.screen"}, {"workspaceDisplayOptions", "view.displayOptions"}, {"documentPreferences", "app.settings"}};
        qApp->installEventFilter(this);
        new DocumentFocusRestore(this,[this]()->QWidget*{if(auto* Clicked=clickedInput())return Clicked;auto* Focus=QApplication::focusWidget();if(searchPanel_&&Focus&&(Focus==searchPanel_||searchPanel_->isAncestorOf(Focus)))return Focus;auto Tab=active();return Tab&&!Tab->loading_?Tab->pane_->InputWidget():nullptr;},[this]{if(clickedInput())return;auto* Focus=QApplication::focusWidget();if(searchPanel_&&Focus&&(Focus==searchPanel_||searchPanel_->isAncestorOf(Focus)))return;auto Tab=active();if(Tab&&!Tab->loading_&&Tab->pane_->IsMarkdown())Tab->pane_->Focus();});
        if (hosted_) {
            viewerEscape_ = new QShortcut(QKeySequence(hc::defaults::edit::AuxiliaryShortcut("viewer.close")), this);
            viewerEscape_->setAutoRepeat(false);
            connect(viewerEscape_, &QShortcut::activated, this, &DocumentWorkspaceWidget::escapeViewer);
        }
        shortcutRouter_ = new DocumentShortcutRouter(this);
        // EPUB editing, image and PDF commands reach the active pane through window-level actions.
        for (const auto& Command : DocumentShortcutRegistry::Commands()) {
            if (!QStringList{"epub-edit", "epub-edit.tree", "epub-edit.source", "image", "image.basic", "image.comic", "pdf", "markdown", "rst", "sqlite", "sqlite.query", "sqlite.grid", "sqlite.schema"}.contains(Command.scope_)
                && !Command.id_.startsWith("view.zoom")) continue;
            auto* Action = new QAction(Command.label_, this); Action->setObjectName(Command.id_); addAction(Action);
            connect(Action, &QAction::triggered, this, [this, FullscreenAction, Id = Command.id_] {
                if (auto Tab = active(); Tab && !Tab->loading_) {
                    if (Id == "image.fullscreen" || Id == "image.fullscreenAlternate" || Id == "pdf.fullscreen") FullscreenAction->trigger();
                    else Tab->pane_->RunViewCommand(Id);
                }
            });
        }
        for (const auto& Command : DocumentShortcutRegistry::Commands()) {
            const auto Name = Commands.key(Command.id_, Command.id_);
            if (auto* Action = findChild<QAction*>(Name)) {
                Action->setProperty("documentCommandId", Command.id_); Action->setProperty("documentDefaultShortcut", Command.key_);
                shortcutRouter_->Register(Command.id_, Action);
            }
        }
        buildMenus();
        if(auto* Fallback=findChild<QShortcut*>("imageFullscreenFallback"))Fallback->setEnabled(false);
        // Scopes follow the focused widget; DocumentShortcutRegistry::FocusContexts names the combinations.
        shortcutRouter_->SetEligibility([this](const QString& Id, QWidget* Focus) {
            auto Tab = active(); const auto Scope = DocumentShortcutRegistry::ScopeOf(Id);
            const auto Within = [Focus](const auto& Test) { for (auto* Widget = Focus; Widget; Widget = Widget->parentWidget()) if (Test(Widget)) return true; return false; };
            const bool InText = Within([](QWidget* Widget) { return qobject_cast<QTextView*>(Widget) != nullptr; });
            const bool EpubEditing = Tab && !Tab->loading_ && Tab->pane_->IsEpubEditing() && Tab->pane_->Owns(Focus);
            if (Scope == "epub") return Tab && !Tab->loading_ && Tab->pane_->IsEpub() && !Tab->pane_->IsEpubEditing() && !qobject_cast<QLineEdit*>(Focus) && !qobject_cast<QPlainTextEdit*>(Focus);
            if(Scope=="markdown")return Tab && !Tab->loading_ && Tab->pane_->IsMarkdown() && Tab->pane_->CanRunViewCommand(Id);
            if(Scope=="rst")return Tab && !Tab->loading_ && Tab->pane_->IsRst() && Tab->pane_->CanRunViewCommand(Id);
            // These toggles are view settings: they work while the source is shown, whichever pane has focus.
            const bool ViewToggle = Id == QLatin1String("text.minimap") || Id == QLatin1String("text.occurrence");
            if (Scope == "text" && Tab && Tab->pane_->HasPreview())return !Tab->loading_ && Tab->pane_->PreviewSourceVisible() && (InText || ViewToggle);
            if (Scope == "text") return Tab && !Tab->loading_ && (Tab->pane_->ViewId() == "text" || (EpubEditing && (InText || ViewToggle)));
            if (Scope == "edit") {
                if (Tab && Tab->pane_->IsVideo()) return false;
                auto* Input = Tab ? Tab->pane_->InputWidget() : nullptr;
                return Input && !Tab->loading_ && (Focus == Input || Input->isAncestorOf(Focus));
            }
            if (Scope == "epub-edit") return EpubEditing;
            if (Scope == "epub-edit.tree") return EpubEditing && Within([](QWidget* Widget) { return Widget->objectName() == "epubResourceTree"; });
            if (Scope == "epub-edit.source") return EpubEditing && InText;
            if (Id == "image.fullscreen" || Id == "image.fullscreenAlternate") return Tab && !Tab->loading_ && Tab->pane_->ViewId() == "image";
            if (Id == "pdf.fullscreen") return Tab && !Tab->loading_ && Tab->pane_->ViewId() == "pdf";
            // 탐색기: 트리에 포커스가 있을 때만(필터 칸 · 이름 입력 칸은 뺀다). Viewer에서 선택한 폴더는 HyperEditor로 넘긴다.
            if (Scope == "explorer") return explorer_ && explorer_->OwnsShortcutFocus(Focus);
            if (Id.startsWith(QLatin1String("workspace."))) return !hosted_ || (Id == QLatin1String("workspace.openFolder") && explorer_);
            if (Id == QLatin1String("view.explorer")) return explorer_ != nullptr;
            if ((Scope == "image" || Scope.startsWith("image.")) && Tab && Tab->pane_->PickingScene()) return false;
            // 화질 패널 안에서는 화살표 · Space · 글자 키가 막대와 단추의 것이다.
            if ((Scope == "image" || Scope.startsWith("image.")) && Within([](QWidget* Widget) { return Widget->objectName() == "imageQualityPanel"; })
                && !QStringList{"image.upscaleToggle", "image.qualityPanel", "image.export", "image.zoomIn", "image.zoomOut", "image.zoomReset"}.contains(Id)) return false;
            if (Scope == "image" || Scope.startsWith("image.") || Scope == "pdf") return Tab && !Tab->loading_ && Tab->pane_->Owns(Focus) && !qobject_cast<QLineEdit*>(Focus)
                && !qobject_cast<QAbstractSpinBox*>(Focus) && !qobject_cast<QComboBox*>(Focus) && Tab->pane_->CanRunViewCommand(Id);
            // SQLite: 작업 창이 포커스 자리(쿼리 편집기 · 그리드 · 스키마 트리)로 범위를 판정한다.
            if (Scope == "sqlite" || Scope.startsWith(QLatin1String("sqlite."))) return Tab && !Tab->loading_ && Tab->pane_->OwnsSqliteScope(Scope, Focus) && Tab->pane_->CanRunViewCommand(Id);
            return true;
        });
        shortcutRouter_->SetFallback([this](QWidget* Focus, QKeyEvent* Key) {
            if (!panelBar_ || (preferences_ && preferences_->isVisible())) return false;
            const auto Tab = active();
            if (!Tab || Tab->closed_ || Tab->loading_ || !Tab->pane_ || !Tab->pane_->HasBook()
                || (Focus != this && !isAncestorOf(Focus)) || Focus->window() != window()) return false;
            return BookReader::From(Tab->pane_)->HostKey(Focus, Key);
        });
        ActionsTrace.End(); hc::document::startup::Scope WatchersTrace("editor.watchers");
        const auto Override = qApp->property("documentViewsConfigDir");
        settingsPath_ = hc::settings::UnifiedConfig::FileName(Override.isValid() ? Override.toString() : hc::settings::DocumentPaths().directory_);
        settingsWatcher_ = new QFileSystemWatcher(this);
        auto* Reload = new QTimer(this); Reload->setSingleShot(true); Reload->setInterval(80);
        connect(settingsWatcher_, &QFileSystemWatcher::directoryChanged, Reload, qOverload<>(&QTimer::start));
        connect(Reload, &QTimer::timeout, this, [this] { refreshPreferencesAsync(); });
        recent_ = new RecentDocumentStore(Override.isValid() ? Override.toString() : hc::settings::DocumentPaths().directory_, this);
        recent_->Load();
        // Another process (HyperViewer or a second HyperEditor) changes the file in the same folder.
        connect(Reload, &QTimer::timeout, recent_, &RecentDocumentStore::ReloadIfChanged);
        if (!hosted_) {
            startPage_ = new DocumentStartPage(recent_, this); startPage_->setObjectName("documentStartPage"); startPage_->hide();
            connect(startPage_, &DocumentStartPage::OpenRequested, this, [this](const RecentDocument& Document) { openRecent(Document); });
            connect(startPage_, &DocumentStartPage::OpenFileRequested, this, [this] { if (auto* Open = findChild<QAction*>("openDocument")) Open->trigger(); });
            connect(startPage_, &DocumentStartPage::NewDocumentRequested, this, [this] { requestNewDocument(startPage_ ? startPage_->findChild<QWidget*>("startNew") : nullptr); });
            connect(startPage_, &DocumentStartPage::ShowAllRequested, this, &DocumentWorkspaceWidget::showRecentDialog);
            connect(startPage_, &DocumentStartPage::FilesDropped, this, [this](const QStringList& Paths) {
                for (const auto& Path : Paths) { if (QFileInfo(Path).isDir()) OpenWorkspace(Path); else openByUser(Path); }
            });
            connect(startPage_, &DocumentStartPage::OpenFolderRequested, this, &DocumentWorkspaceWidget::showOpenFolderDialog);
            setAcceptDrops(true);
            // 문서가 하나도 없는 중앙 영역에 보인다(도구 창은 그대로).
            docks_->setCentralPlaceholderWidget(startPage_);
        }
        connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState State) { if (State == Qt::ApplicationActive) refreshPreferencesAsync(); });
        externalWatcher_ = new mrst::ExternalChangeWatcher(this);
        connect(externalWatcher_, &mrst::ExternalChangeWatcher::sigFileChanged, this, [this](const QString& Path) { externalChange(Path, false); });
        connect(externalWatcher_, &mrst::ExternalChangeWatcher::sigFileVanished, this, [this](const QString& Path) { externalChange(Path, true); });
        connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState State) { if (State == Qt::ApplicationActive) externalWatcher_->recheckAll(); });
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed,
            this, [this] { RefreshWorkspaceIcons(*this); });
        // DockTabBar restores its own font during the style change. Recheck the active mode after it settles.
        const auto RestoreVideoTabs = [this] {
            if (docks_ && docks_->property("hc.videoTabs").toBool()) ApplyVideoTabFonts(docks_, true);
        };
        auto& Theme = fm::style::ThemeManager::instance();
        connect(&Theme, &fm::style::ThemeManager::changed, this, RestoreVideoTabs, Qt::QueuedConnection);
        connect(&Theme, &fm::style::ThemeManager::fontsChanged, this, RestoreVideoTabs, Qt::QueuedConnection);
        WatchersTrace.End();
        if (explorerTool_) shortcutRouter_->AddScope(explorerTool_);
        { hc::document::startup::Scope Trace("editor.preferences"); refreshPreferences(); }
        { hc::document::startup::Scope Trace("editor.icons"); RefreshWorkspaceIcons(*this); }
        { hc::document::startup::Scope Trace("editor.windowSize"); windowSize_ = std::make_unique<DocumentWindowSize>(this, hosted_, [this](const QString& Error) { ShowShellError(Error); }); }
    }
    namespace
    {
        // A menu row that needs its own label or visibility forwards to the source command.
        // The key is shown as text so the binding is not registered twice.
        QAction* MakeProxy(QAction* Source, const QString& Label, QObject* Parent, const QString& Name = {}, bool ShowKey = true)
        {
            auto* Proxy = new QAction(Parent); if (!Name.isEmpty()) Proxy->setObjectName(Name);
            const auto Sync = [Proxy, Source, Label, ShowKey] {
                const auto Key = Source->shortcut().toString(QKeySequence::NativeText);
                Proxy->setText(ShowKey && !Key.isEmpty() ? Label + QLatin1Char('\t') + Key : Label);
                Proxy->setToolTip(Key.isEmpty() ? Label : QStringLiteral("%1 (%2)").arg(Label, Key));
                Proxy->setEnabled(Source->isEnabled()); Proxy->setIcon(Source->icon()); Proxy->setIconVisibleInMenu(true);
                Proxy->setCheckable(Source->isCheckable()); Proxy->setChecked(Source->isChecked());
            };
            Sync(); QObject::connect(Source, &QAction::changed, Proxy, Sync);
            QObject::connect(Proxy, &QAction::triggered, Source, [Source] { Source->trigger(); });
            Proxy->setProperty("documentProxyOf", Source->objectName());
            return Proxy;
        }
        QAction* Separator(QObject* Parent) { auto* Action = new QAction(Parent); Action->setSeparator(true); return Action; }
    }
    QAction* DocumentWorkspaceWidget::scoped(QAction* Action, quint32 Kinds)
    {
        if (!Action) return Action;
        viewKinds::Set(Action, Kinds); kindActions_.append(Action); return Action;
    }
    void DocumentWorkspaceWidget::buildMenus()
    {
        using K = DocumentViewKind; using namespace viewKinds;
        const auto A = [this](const char* Name) { return findChild<QAction*>(QString::fromLatin1(Name), Qt::FindDirectChildrenOnly); };
        const quint32 Editing = TextEditing;
        const quint32 Saving = All & ~Reading;
        // 파일
        fileMenu_ = menu_->addMenu(tr("파일(&F)")); fileMenu_->setObjectName("documentFileMenu");
        if (!hosted_) fileMenu_->addAction(scoped(A("newDocument"), Of({K::None, K::Comic, K::Text, K::MarkdownPreview, K::RstPreview, K::MarkdownEdit, K::RstEdit, K::EpubRead, K::EpubEdit, K::Sqlite})));
        fileMenu_->addAction(A("openDocument"));
        fileMenu_->addAction(A("workspace.openFolder"));
        if (!hosted_) fileMenu_->addAction(fm::style::themedGlyphIcon(fm::style::Glyph::Server, this), tr("SSH 폴더 열기…"), this, [this] {
            auto Profiles = settings::Repository(DocumentConfigDirectory()).Read(settings::Section::Connections).toObject();
            QStringList Labels, Roots;
            for (const auto &Value : Profiles["items"].toArray()) {
                auto Item = Value.toObject();
                auto Root = "sftp://" + Item["id"].toString() + "/";
                if (!RemotePath(Root)) continue;
                auto Label = Item["name"].toString() + " · " + Item["user"].toString() + "@" + Item["host"].toString();
                if (Labels.contains(Label)) Label += " · " + Item["id"].toString();
                Labels.append(Label);
                Roots.append(Root);
            }
            if (Labels.isEmpty()) { ShowShellError(tr("연결 관리에서 SSH 서버를 먼저 등록하세요.")); return; }
            bool Ok = false;
            auto Choice = hc::ui::InputDialog::getItem(this, tr("SSH 폴더 열기"), tr("서버"), Labels, 0, false, &Ok);
            if (Ok && Labels.contains(Choice)) OpenWorkspace(Roots.at(Labels.indexOf(Choice)));
        });
        fileMenu_->addAction(scoped(A("reloadDocument"), Documents));
        fileMenu_->addAction(A("editHwpDocument"));
        fileMenu_->addSeparator();
        fileMenu_->addAction(scoped(A("saveDocument"), Saving));
        fileMenu_->addAction(scoped(A("saveDocumentAs"), Saving));
        fileMenu_->addAction(scoped(MakeProxy(A("saveDocumentAs"), tr("사본 저장…"), this, "saveDocumentCopy"), Reading));
        fileMenu_->addAction(A("epubReopenDocument"));
        fileMenu_->addAction(A("resolveDocumentConflict"));
        fileMenu_->addSeparator();
        // SQLite 작업 창은 인쇄 · 복구 대상이 아니다(내보내기 · 커밋을 쓴다).
        fileMenu_->addAction(scoped(A("printDocument"), All & ~Epub & ~Of({K::Sqlite, K::Video})));
        fileMenu_->addAction(scoped(A("previewDocument"), All & ~Epub & ~Of({K::Sqlite, K::Video})));
        fileMenu_->addSeparator();
        fileMenu_->addAction(scoped(A("documentRecovery"), All & ~Epub & ~Of({K::Sqlite, K::Video})));
        auto* Recover = new QMenu(tr("복구"), fileMenu_); Recover->setObjectName("documentRecoveryMenu");
        Recover->menuAction()->setProperty("documentIconName", "refresh");
        Recover->addAction(MakeProxy(A("documentRecovery"), tr("복구 목록…"), Recover, {}, false));
        Recover->addAction(A("epubDraftRecovery"));
        fileMenu_->addAction(scoped(Recover->menuAction(), Epub));
        fileMenu_->addSeparator();
        fileMenu_->addAction(scoped(A("closeDocument"), Documents));
        if (!hosted_) fileMenu_->addAction(A("workspace.close"));
        recentAnchor_ = fileMenu_->addSeparator();
        // The recent section is rebuilt from the in-memory list each time the menu opens (no disk access).
        connect(fileMenu_, &QMenu::aboutToShow, this, &DocumentWorkspaceWidget::refreshRecentMenu);
        // 편집
        editMenu_ = menu_->addMenu(tr("편집(&E)")); editMenu_->setObjectName("documentEditMenu");
        const quint32 Undo = Editing | Of({K::None, K::Pdf, K::Image});
        editMenu_->addAction(scoped(A("undoDocument"), Undo));
        editMenu_->addAction(scoped(A("redoDocument"), Undo));
        editMenu_->addSeparator();
        editMenu_->addAction(scoped(A("edit.cut"), Editing));
        editMenu_->addAction(scoped(A("edit.copy"), Editing | Of({K::Pdf, K::EpubRead, K::MarkdownPreview, K::RstPreview})));
        editMenu_->addAction(scoped(MakeProxy(A("edit.copy"), tr("이미지 복사"), this, "edit.copyImage"), Of(K::Image)));
        editMenu_->addAction(scoped(MakeProxy(A("edit.copy"), tr("현재 쪽 이미지 복사"), this, "edit.copyPage"), Of(K::Comic)));
        editMenu_->addAction(scoped(MakeProxy(A("edit.copy"), tr("현재 이미지 복사"), this, "edit.copyStrip"), Of(K::Webtoon)));
        editMenu_->addAction(scoped(A("edit.paste"), Editing));
        editMenu_->addAction(scoped(A("edit.delete"), Editing));
        editMenu_->addAction(scoped(A("edit.selectAll"), Editing | Of({K::Pdf, K::MarkdownPreview, K::RstPreview})));
        editMenu_->addSeparator();
        editMenu_->addAction(scoped(A("text.find"), Editing | Of({K::MarkdownPreview, K::RstPreview})));
        if (auto* Book = A("epub.focus-search")) editMenu_->addAction(scoped(MakeProxy(Book, tr("책에서 찾기…"), this, "epub.findInBook"), Of(K::EpubRead)));
        editMenu_->addAction(scoped(A("text.replace"), Editing));
        editMenu_->addAction(scoped(A("text.findNext"), Editing));
        editMenu_->addAction(scoped(A("text.findPrev"), Editing));
        editMenu_->addAction(scoped(A("text.goToLine"), Editing));
        // 색 표시: the target word and the marks belong to the active editor, so the items are made when it opens.
        auto* Colours = new QMenu(tr("색 표시"), editMenu_); Colours->setObjectName("wordMarkMenu");
        Colours->menuAction()->setProperty("documentIconName", "annotation-highlight");
        connect(Colours, &QMenu::aboutToShow, this, [this, Colours] {
            Colours->clear();
            auto Tab = active();
            auto* Text = Tab && !Tab->loading_ ? Tab->pane_->findChild<QTextView*>() : nullptr;
            if (auto* Marks = Text ? Text->Marks() : nullptr)
                Marks->FillMenu(Colours, [this](const QString& Id) {
                    auto* Command = findChild<QAction*>(Id, Qt::FindDirectChildrenOnly);
                    return Command ? Command->shortcut() : QKeySequence();
                });
        });
        editMenu_->addAction(scoped(Colours->menuAction(), Editing));
        auto* EditAnchor = scoped(Separator(editMenu_), All); editMenu_->addAction(EditAnchor);
        editMenu_->addAction(scoped(A("document.findInFiles"), Of(K::None) | Editing | Of({K::EpubRead, K::MarkdownPreview, K::RstPreview})));
        editMenu_->addAction(scoped(A("document.replaceInFiles"), Of(K::None) | Editing | Of({K::EpubRead, K::MarkdownPreview, K::RstPreview})));
        // 보기: the view inserts its items before the common tail.
        viewMenu_ = menu_->addMenu(tr("보기(&V)")); viewMenu_->setObjectName("documentViewMenu");
        auto* ViewAnchor = viewMenu_->addSeparator();
        viewMenu_->addAction(scoped(A("view.previewBeside"), viewKinds::Markup));
        auto* Fullscreen = A("view.fullscreen"); Fullscreen->setText(tr("전체 화면") + QStringLiteral("\tF11"));
        connect(viewMenu_, &QMenu::aboutToShow, this, [this, Fullscreen] {
            const auto Tab = active();
            const auto Keys = Tab && Tab->pane_->ViewId() == "image"
                ? QKeySequence::listToString(DocumentShortcutRegistry::ImageFullscreenKeys(shortcutRouter_->Bindings()), QKeySequence::NativeText)
                : QStringLiteral("F11");
            Fullscreen->setText(Keys.isEmpty() ? tr("전체 화면") : tr("전체 화면") + QLatin1Char('\t') + Keys);
        });
        viewMenu_->addAction(scoped(Fullscreen, All & ~viewKinds::Markup & ~Of(K::Video)));
        chromeMenu_ = viewMenu_->addMenu(tr("화면 구성")); chromeMenu_->setObjectName("documentChromeMenu");
        chromeMenu_->menuAction()->setProperty("documentIconName", "view-preview");
        chromeMenu_->addAction(A("workspaceDisplayOptions"));
        for (const auto& Item : {std::pair{QString("view.toolbar"), tr("도구모음")}, std::pair{QString("view.statusBar"), tr("상태표시줄")}}) {
            auto* Action = new QAction(Item.second, this); Action->setObjectName(Item.first); Action->setCheckable(true); addAction(Action);
            connect(Action, &QAction::triggered, this, [this, Which = Item.first == "view.toolbar" ? WorkspaceChromeController::Part::Toolbar : WorkspaceChromeController::Part::Status, Action] {
                setChromePart(Which, Action->isChecked());
            });
            chromeMenu_->addAction(Action);
        }
        chromeMenu_->addSeparator();
        auto* ViewOnly = new QAction(tr("이 보기에만 적용"), this); ViewOnly->setObjectName("view.chromeViewOnly"); ViewOnly->setCheckable(true); addAction(ViewOnly);
        connect(ViewOnly, &QAction::toggled, this, [this](bool Enabled) { chrome_->SetActiveViewOnly(Enabled); emit ChromeSettingsChanged(chrome_->Settings()); });
        chromeMenu_->addAction(ViewOnly);
        auto* Reset = new QAction(tr("모든 보기 권장값으로"), this); Reset->setObjectName("view.chromeReset"); addAction(Reset);
        connect(Reset, &QAction::triggered, this, [this] { chrome_->ResetParts(); emit ChromeSettingsChanged(chrome_->Settings()); refreshChromeChecks(); });
        chromeMenu_->addAction(Reset);
        connect(chromeMenu_, &QMenu::aboutToShow, this, &DocumentWorkspaceWidget::refreshChromeChecks);
        themeMenu_ = viewMenu_->addMenu(tr("테마")); themeMenu_->setObjectName("documentThemeMenu");
        themeMenu_->menuAction()->setProperty("documentIconName", "theme-toggle");
        auto* Themes = new QActionGroup(themeMenu_); Themes->setExclusive(true);
        for (const auto& Mode : {QString("product"), QString("system"), QString("light"), QString("dark")}) {
            auto* Action = themeMenu_->addAction(Mode == "product" ? tr("본체 따르기") : Mode == "system" ? tr("시스템") : Mode == "light" ? tr("라이트") : tr("다크"));
            Action->setCheckable(true); Action->setData(Mode); Themes->addAction(Action);
            connect(Action, &QAction::triggered, this, [this, Mode] {
                DocumentThemeAdapter::SetMode(Mode); auto Settings = chrome_->Settings(); Settings["themeMode"] = Mode;
                chrome_->ApplySettings(Settings); emit ChromeSettingsChanged(Settings);
            });
        }
        connect(themeMenu_, &QMenu::aboutToShow, this, [this] {
            const auto Mode = chrome_->Settings()["themeMode"].toString("product");
            for (auto* Action : themeMenu_->actions()) Action->setChecked(Action->data().toString() == Mode);
        });
        // 도구 창 켜기 · 끄기와 창 배치(이름 붙인 배치 · 잠금). EPUB 보기의 ‘배치’와 겹치지 않게 ‘창 배치’.
        viewMenu_->addSeparator();
        if (auto* Explorer = A("view.explorer")) viewMenu_->addAction(Explorer);
        toolMenu_ = viewMenu_->addMenu(tr("도구 창")); toolMenu_->setObjectName("documentToolMenu");
        toolMenu_->menuAction()->setProperty("documentIconName", "toc-toggle");
        connect(toolMenu_, &QMenu::aboutToShow, this, [this] { fillToolMenu(toolMenu_); });
        layoutMenu_ = viewMenu_->addMenu(tr("창 배치")); layoutMenu_->setObjectName("documentLayoutMenu");
        layoutMenu_->menuAction()->setProperty("documentIconName", "view-split");
        connect(layoutMenu_, &QMenu::aboutToShow, this, [this] { fillLayoutMenu(layoutMenu_); });
        viewMenu_->addSeparator();
        viewMenu_->addAction(scoped(A("tab.next"), Documents));
        viewMenu_->addAction(scoped(A("tab.previous"), Documents));
        // 도구
        toolsMenu_ = menu_->addMenu(tr("도구(&T)")); toolsMenu_->setObjectName("documentToolsMenu");
        toolsMenu_->addAction(A("captureScreen"));
        toolsMenu_->addSeparator();
        auto* Keys = new QAction(tr("단축키…"), this); Keys->setObjectName("app.shortcuts"); addAction(Keys);
        connect(Keys, &QAction::triggered, this, [this] { showPreferences(); if (preferences_) preferences_->ShowPage(QStringLiteral("shortcuts")); });
        toolsMenu_->addAction(Keys);
        toolsMenu_->addAction(A("documentPreferences"));
        chrome_->SetModeMenuBefore(toolsMenu_->menuAction());
        chrome_->SetEditMenu(editMenu_, EditAnchor);
        chrome_->SetViewMenu(viewMenu_, ViewAnchor);
        // The common toolbar holds only the document group (prototype toolbar items before ‖).
        const auto Tool = [this](QAction* Source, const QString& Label, quint32 Kinds) {
            auto* Proxy = MakeProxy(Source, Label, this, QStringLiteral("toolbar.") + Source->objectName(), false);
            toolbar_->addAction(scoped(Proxy, Kinds)); return Proxy;
        };
        if (hosted_) {
            auto* Leading = new QWidget(toolbar_);
            Leading->setFixedWidth(4);
            scoped(toolbar_->addWidget(Leading), Of(K::Video));
        }
        Tool(A("newDocument"), tr("새 문서"), Of({K::None, K::Text, K::MarkdownPreview, K::RstPreview, K::MarkdownEdit, K::RstEdit}))->setVisible(!hosted_);
        Tool(A("openDocument"), tr("열기"), All);
        Tool(A("saveDocument"), tr("저장"), Of({K::None, K::Video, K::Text, K::MarkdownPreview, K::RstPreview, K::MarkdownEdit, K::RstEdit, K::Pdf, K::Image, K::EpubEdit}));
        Tool(A("printDocument"), tr("인쇄"), Of(K::Pdf));
        const quint32 History = Of({K::None, K::Video, K::Text, K::MarkdownEdit, K::RstEdit, K::Image, K::EpubEdit});
        toolbar_->addAction(scoped(Separator(this), History));
        Tool(A("undoDocument"), tr("실행 취소"), History);
        Tool(A("redoDocument"), tr("다시 실행"), History);
        auto* Hwp = A("editHwpDocument"); toolbar_->addAction(Hwp);
        if (auto* Button = qobject_cast<QToolButton*>(toolbar_->widgetForAction(Hwp))) Button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        // 오른쪽 끝: 창 배치 고르개(보기 › 창 배치와 같은 메뉴). 임베드에는 두지 않는다.
        if (!hosted_) {
            auto* Spacer = new QWidget(toolbar_); Spacer->setObjectName("documentToolbarSpacer"); Spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
            toolbar_->addWidget(Spacer);
            auto* LayoutButton = new QToolButton(toolbar_); LayoutButton->setObjectName("documentLayoutButton");
            LayoutButton->setToolButtonStyle(Qt::ToolButtonTextOnly); LayoutButton->setPopupMode(QToolButton::InstantPopup);
            LayoutButton->setMenu(layoutMenu_); LayoutButton->setText(tr("창 배치: %1").arg(tr("기본")));
            LayoutButton->setToolTip(tr("창 배치 — 도구 창의 자리를 이름 붙여 저장하고 바꿉니다."));
            toolbar_->addWidget(LayoutButton);
        }
        applyKind(DocumentViewKind::None);
    }
    DocumentViewKind DocumentWorkspaceWidget::CurrentKind() const
    {
        const auto Tab = active();
        return Tab && Tab->pane_ ? Tab->pane_->Kind() : DocumentViewKind::None;
    }
    void DocumentWorkspaceWidget::applyKind(DocumentViewKind Kind)
    {
        if (kindApplied_ && Kind == appliedKind_) return;
        kindApplied_ = true; appliedKind_ = Kind;
        if (Kind == DocumentViewKind::Video && hosted_ && !property("hc.quickPreview").toBool()) {
            toolbar_->setProperty("hc.videoTools", true);
            toolbar_->setProperty("fmToolBarItemSpacing", 4);
            toolbar_->layout()->setSpacing(4);
            if (searchTool_ && searchTool_->isAutoHidden() && !searchTool_->isClosed()) {
                searchTool_->setProperty("hc.videoHidden", true);
                searchTool_->toggleView(false);
            }
        } else if (hosted_ && toolbar_->property("hc.videoTools").toBool()) {
            toolbar_->setProperty("hc.videoTools", false);
            toolbar_->setProperty("fmToolBarItemSpacing", QVariant());
            toolbar_->layout()->setSpacing(toolbar_->style()->pixelMetric(QStyle::PM_ToolBarItemSpacing, nullptr, toolbar_));
            if (searchTool_ && searchTool_->property("hc.videoHidden").toBool()) {
                searchTool_->setProperty("hc.videoHidden", false);
                searchTool_->toggleView(true);
            }
        }
        if (Kind == DocumentViewKind::Video && hosted_ && !parentWidget() && !property("hc.quickPreview").toBool()
            && !findChild<QWidget*>("documentWindowChrome", Qt::FindDirectChildrenOnly)) {
            // F3의 실제 최상위 창에만 제품 제목 표시줄을 둔다. 미리 보기에는 부모 창의 테두리가 있다.
            auto* Chrome = new fm::ui::WindowChrome(this, this);
            Chrome->setObjectName("documentWindowChrome");
            static_cast<QVBoxLayout*>(layout())->insertWidget(0, Chrome);
            Chrome->show();
        }
        for (const auto& Action : kindActions_) if (Action) Action->setVisible(viewKinds::Applies(Action, Kind));
        if (auto* Draft = findChild<QAction*>("epubDraftRecovery", Qt::FindDirectChildrenOnly)) Draft->setVisible(!hosted_);
        if (auto* New = findChild<QAction*>("toolbar.newDocument", Qt::FindDirectChildrenOnly); New && hosted_) New->setVisible(false);
    }
    void DocumentWorkspaceWidget::setChromePart(WorkspaceChromeController::Part Which, bool Visible)
    {
        chrome_->SetPart(Which, Visible, chrome_->ActiveViewOnly());
        emit ChromeSettingsChanged(chrome_->Settings());
        refreshChromeChecks();
    }
    void DocumentWorkspaceWidget::refreshChromeChecks()
    {
        const QSignalBlocker Block(this);
        if (auto* Menu = findChild<QAction*>("workspaceDisplayOptions", Qt::FindDirectChildrenOnly)) Menu->setChecked(chrome_->MenuVisible());
        if (auto* Toolbar = findChild<QAction*>("view.toolbar", Qt::FindDirectChildrenOnly)) Toolbar->setChecked(chrome_->ToolbarVisible());
        if (auto* Status = findChild<QAction*>("view.statusBar", Qt::FindDirectChildrenOnly)) Status->setChecked(chrome_->StatusVisible());
        if (auto* ViewOnly = findChild<QAction*>("view.chromeViewOnly", Qt::FindDirectChildrenOnly)) { const QSignalBlocker Quiet(ViewOnly); ViewOnly->setChecked(chrome_->ActiveViewOnly()); }
    }
    void DocumentWorkspaceWidget::updateTitle()
    {
        if (parentWidget()) return;
        const auto Tab = active();
        if (hosted_) {
            const auto Title = Tab && Tab->remote_ ? tr("%1 — %2 — HyperViewer").arg(documentName(*Tab), Tab->remote_->name_)
                                                   : Tab && Tab->pane_->IsVideo() ? tr("%1 — HyperViewer").arg(documentName(*Tab))
                                                   : QStringLiteral("HyperViewer");
            if (windowTitle() != Title) setWindowTitle(Title);
            return;
        }
        QString Title = QStringLiteral("HyperEditor");
        if (Tab) {
            const auto Name = documentName(*Tab);
            const auto Kind = Tab->pane_->Kind();
            const auto Mode = Kind == DocumentViewKind::EpubEdit ? tr("EPUB 편집") : Kind == DocumentViewKind::EpubRead ? tr("읽기") : QString();
            if (!Name.isEmpty()) Title = Name + (Mode.isEmpty() ? QString() : QStringLiteral(" — ") + Mode) + QStringLiteral(" — HyperEditor");
        }
        if (Tab && Tab->remote_) {
            const auto &Remote = *Tab->remote_;
            const auto Folder = QDir::fromNativeSeparators(Remote.display_).section('/', -2, -2);
            const auto Host = tr("%1 (%2)").arg(Folder.isEmpty() ? QStringLiteral("/") : Folder, Remote.name_);
            // PC 의 문서는 어느 PC 의 어느 폴더인지 함께 보인다.
            Title = tr("%1%2 — %3 — HyperEditor").arg(documentName(*Tab), Tab->Dirty() ? " *" : "", Remote.server_.peer_
                ? Remote.name_ + Remote.display_.left(Remote.display_.lastIndexOf('\\')).prepend(' ') : Host);
        }
        // 워크스페이스 창: ‘문서 — 워크스페이스 — HyperEditor’.
        if (!workspaceRoot_.isEmpty() && !(Tab && Tab->remote_)) {
            const auto Name = folderName(workspaceRoot_);
            Title = Title == QLatin1String("HyperEditor") ? Name + QStringLiteral(" — HyperEditor") : Title.chopped(int(QStringLiteral(" — HyperEditor").size())) + QStringLiteral(" — ") + Name + QStringLiteral(" — HyperEditor");
        }
        if (windowTitle() != Title) setWindowTitle(Title);
    }
    void DocumentWorkspaceWidget::contextMenuEvent(QContextMenuEvent* Event)
    {
        Event->accept();
        // Chrome surfaces do not handle the event themselves; it arrives here with the hit position.
        auto* Hit = childAt(Event->pos());
        const auto Within = [Hit](const QWidget* Widget) { return Widget && Hit && (Hit == Widget || Widget->isAncestorOf(Hit)); };
        if (Within(statusSlot_)) { showStatusMenu(Event->globalPos()); return; }
        if (Within(menu_)) { showChromeMenu(Event->globalPos(), false); return; }
        if (Within(toolbar_)) { showChromeMenu(Event->globalPos(), true); return; }
        // 문서 탭의 메뉴는 도킹 관리자가 연결점(showDocumentMenu)으로 부른다.
        for (const auto& Each : documents_)
            if (Each->pane_ && Within(Each->pane_->PrimaryToolbar())) { showChromeMenu(Event->globalPos(), true); return; }
    }
    DocumentWorkspaceWidget::~DocumentWorkspaceWidget()
    {
        if (panelBar_ && qApp) qApp->removeNativeEventFilter(this);
        // 사라지는 창이 다른 창의 라우팅(열린 워크스페이스 고르기)에 잡히지 않게 먼저 푼다.
        workspace::Registry::Instance().Unbind(this);
        windowSize_->Save();
        // 격리 호스트의 설정 창이 빌린 지역 스타일은 창을 지우기 전에 거둔다(finished 없이 지워지는 길).
        if (preferences_) DocumentThemeAdapter::ReleaseLocal(*preferences_);
        for (const auto& Tab : documents_) if (Tab->externalPrompt_) DocumentThemeAdapter::ReleaseLocal(*Tab->externalPrompt_);
        delete preferences_.data();
        for (const auto& Tab : documents_) if (Tab->pane_) Tab->pane_->ReturnToolbar();
        // Children can emit modified/history signals while their PDF or image
        // resources are closed. Disconnect before members start destruction.
        for(const auto& Tab:documents_){Tab->closed_=true;Tab->cancellation_->request_stop();}
        for(auto* Child:findChildren<QObject*>())QObject::disconnect(Child,nullptr,this,nullptr);
        DocumentThemeAdapter::ReleaseLocal(*this);
    }
    void DocumentWorkspaceWidget::RestoreWindowSize()
    {
        windowSize_->Restore();
        // A hidden HyperViewer can be reused for the next F3 open.
        initialComicFitPending_ = true;
    }
    void DocumentWorkspaceWidget::fitInitialComicWindow()
    {
        if (!initialComicFitPending_ || !isVisible()) return;
        if (!isWindow() || property("hc.quickPreview").toBool() || isMaximized() || isMinimized() || isFullScreen()
            || documents_.size() > 1) {
            initialComicFitPending_ = false;
            return;
        }
        const auto Tab = active();
        if (!Tab || Tab->loading_) return;
        const auto* Reader = qobject_cast<ImageReadingView*>(Tab->pane_->InputWidget());
        if (Reader && Reader->window() == this && !Reader->isVisible()) return;
        // 방금 숨긴 도구 줄은 배치가 끝나야 자리를 내준다. 그 전에 재면 창이 그 높이만큼 크게 남는다.
        QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
        const auto Delta = Reader && Reader->window() == this && Tab->error_.isEmpty()
            ? Reader->InitialComicHeightDelta() : std::optional<int>{0};
        if (!Delta) return;
        initialComicFitPending_ = false;
        windowSize_->FitInitialHeight(*Delta);
    }
    void DocumentWorkspaceWidget::showPreferences()
    {
        if (preferences_) { preferences_->showNormal(); preferences_->raise(); preferences_->activateWindow(); return; }
        // The DLL viewer owns its top-level window in the isolated host.
        // Preferences remain modeless so each viewer window accepts input independently.
        const auto Tab = active();
        const auto Scope = Tab && Tab->pane_->ViewId() == "image" ? QStringLiteral("image") : QString{};
        auto* Dialog = new DocumentSettingsDialog(settingsPath_, findChildren<QAction*>(), hosted_ ? nullptr : this, Scope);
        if (hosted_) DocumentThemeAdapter::InstallLocalWindow(*Dialog, *this);
        preferences_ = Dialog; Dialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(Dialog, &DocumentSettingsDialog::PreferencesSaved, this, &DocumentWorkspaceWidget::refreshPreferences);
        connect(Dialog, &DocumentSettingsDialog::ClearRecentRequested, this, &DocumentWorkspaceWidget::clearRecent);
        connect(Dialog, &DocumentSettingsDialog::RecoveryManagerRequested, this, [this] { ShowRecoveryManager(); });
        if (!hosted_) Dialog->setWindowModality(Qt::WindowModal);
        const auto Available = screen()->availableGeometry();
        const auto Center = mapToGlobal(rect().center());
        Dialog->move(qBound(Available.left(), Center.x() - Dialog->width() / 2, qMax(Available.left(), Available.right() - Dialog->width())),
            qBound(Available.top(), Center.y() - Dialog->height() / 2, qMax(Available.top(), Available.bottom() - Dialog->height())));
        Dialog->show();
        // Keep the preferences window visible when the host starts hidden.
        if (hosted_) ShowWindow(reinterpret_cast<HWND>(Dialog->winId()), SW_SHOWNORMAL);
        Dialog->raise(); Dialog->activateWindow();
    }
    void DocumentWorkspaceWidget::externalChange(const QString& Path, bool Missing)
    {
        for (const auto& Tab : documents_) {
            if (Tab->closed_ || Tab->loading_ || Tab->saving_ || (!Tab->originalAuthority_ && !Tab->pane_->IsVideo()) ||
                QString::compare(QFileInfo(Tab->path_).absoluteFilePath(), Path, Qt::CaseInsensitive) != 0) continue;
            Tab->error_ = Missing ? "document-external-missing" : "document-external-changed";
            update();
            if (Missing && Tab->pane_->Video()) Tab->pane_->Video()->SourceMissing();
            if (Missing || Tab->externalPrompt_) return;
            if (!Tab->Dirty() && externalWatcher_->action() == mrst::ExternalChangeWatcher::Action::Reload) { load(Tab); return; }
            // Nonblocking: an IPC request must not wait on a nested dialog loop.
            auto* Dialog = new hc::ui::MessageDialog(QMessageBox::Warning, tr("원본 파일 변경"),
                tr("%1이 다른 프로그램에서 변경되었습니다. 다시 읽으면 현재 편집 내용이 대체됩니다.").arg(QFileInfo(Path).fileName()),
                QMessageBox::Yes | QMessageBox::No, hosted_ ? nullptr : this);
            if (hosted_) DocumentThemeAdapter::InstallLocalWindow(*Dialog, *this);
            Tab->externalPrompt_ = Dialog;
            Dialog->setObjectName("externalChangePrompt"); Dialog->setDefaultButton(QMessageBox::No);
            Dialog->setAttribute(Qt::WA_DeleteOnClose); Dialog->setWindowModality(Qt::NonModal);
            const auto Revision = Tab->Revision(); const auto Generation = Tab->session_->Snapshot().generation_;
            connect(this, &QObject::destroyed, Dialog, &QObject::deleteLater);
            connect(Dialog, &QDialog::finished, this, [this, Tab, Revision, Generation](int Result) {
                if (Result == QMessageBox::Yes && !Tab->closed_ && !Tab->loading_ && !Tab->saving_ &&
                    Revision == Tab->Revision() && Generation == Tab->session_->Snapshot().generation_) load(Tab, true);
            });
            Dialog->show(); if (hosted_) ShowWindow(reinterpret_cast<HWND>(Dialog->winId()), SW_SHOWNORMAL);
            Dialog->raise(); Dialog->activateWindow(); return;
        }
    }
    namespace
    {
        QString SettingsSignature(const QString& Path)
        {
            hc::startup::Span InputTrace("input.settings.probe");
            auto Files = DocumentThemeAdapter::ProductThemeFiles(QFileInfo(Path).absolutePath());
            Files.prepend(Path);
            QStringList Parts;
            for (const auto& File : Files) {
                const auto Print = mrst::ExternalChangeWatcher::fingerprintOf(File);
                Parts.append(QStringLiteral("%1:%2:%3").arg(Print.exists).arg(Print.size).arg(Print.lastModifiedUtcMs));
            }
            return Parts.join('|');
        }
        QString SettingsWatchDirectory(const QString& Path)
        {
            auto Directory = QFileInfo(Path).absolutePath();
            while (!QDir(Directory).exists()) {
                const auto Parent = QFileInfo(Directory).absolutePath();
                if (Parent == Directory) return {};
                Directory = Parent;
            }
            return Directory;
        }
    }
    QString DocumentWorkspaceWidget::settingsSignature() const
    {
        return SettingsSignature(settingsPath_);
    }
    bool DocumentWorkspaceWidget::settingsChanged() const
    {
        // A settings folder created after start is watched only once refreshPreferences() runs.
        const auto Directory = QFileInfo(settingsPath_).absolutePath();
        return settingsSignature() != settingsSignature_ || (QDir(Directory).exists() && !settingsWatcher_->directories().contains(Directory));
    }
    namespace
    {
        // Everything refreshPreferences() reads from disk; parsed off the GUI thread when it can be.
        struct PreferencesInput
        {
            QJsonObject product_, root_;
            bool loaded_ = false;
            QString error_, signature_, directory_;
            bool changed_ = true;
        };
        PreferencesInput ReadPreferences(const QString& SettingsPath)
        {
            PreferencesInput Input;
            // The watcher sees HyperCommander.json in the same folder, so product theme edits reach open windows.
            Input.product_ = DocumentThemeAdapter::ReadProductTheme(QFileInfo(SettingsPath).absolutePath());
            Input.loaded_ = hc::settings::UnifiedConfig::Load(SettingsPath, Input.root_, Input.error_);
            return Input;
        }
    }
    void DocumentWorkspaceWidget::watchSettingsFolder()
    {
        const auto Directory = SettingsWatchDirectory(settingsPath_);
        if (!Directory.isEmpty() && !settingsWatcher_->directories().contains(Directory)) settingsWatcher_->addPath(Directory);
    }
    void DocumentWorkspaceWidget::refreshPreferences()
    {
        // Taken before reading: a write during the read is seen by the next check.
        settingsSignature_ = settingsSignature();
        // A read still in flight is older than this one and is dropped.
        ++preferencesGeneration_;
        watchSettingsFolder();
        const auto Input = ReadPreferences(settingsPath_);
        applyPreferences(Input.product_, Input.loaded_, Input.root_, Input.error_);
    }
    void DocumentWorkspaceWidget::refreshPreferencesAsync()
    {
        // Activation never stats a settings path on the input thread. Coalesce both
        // probing and parsing: one immutable request in flight, at most one follow-up.
        if (preferencesReading_) { preferencesAgain_ = true; return; }
        preferencesReading_ = true;
        const auto Generation = ++preferencesGeneration_;
        const auto Path = settingsPath_;
        auto* Watcher = new QFutureWatcher<PreferencesInput>(this);
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Generation, Path] {
            const auto Input = Watcher->result(); Watcher->deleteLater(); preferencesReading_ = false;
            if (Generation == preferencesGeneration_ && Path == settingsPath_) {
                settingsSignature_ = Input.signature_;
                if (!Input.directory_.isEmpty() && !settingsWatcher_->directories().contains(Input.directory_))
                    settingsWatcher_->addPath(Input.directory_);
                if (Input.changed_) applyPreferences(Input.product_, Input.loaded_, Input.root_, Input.error_);
            }
            if (std::exchange(preferencesAgain_, false)) refreshPreferencesAsync();
        });
        Watcher->setFuture(QtConcurrent::run([Path, Previous = settingsSignature_] {
            const auto Signature = SettingsSignature(Path); // before reading: a concurrent write is detected next time
            auto Input = Signature == Previous ? PreferencesInput{} : ReadPreferences(Path);
            Input.changed_ = Signature != Previous;
            Input.signature_ = Signature;
            Input.directory_ = SettingsWatchDirectory(Path);
            return Input;
        }));
    }
    void DocumentWorkspaceWidget::applyPreferences(const QJsonObject& Product, bool Loaded, const QJsonObject& Root, const QString& Error)
    {
        DocumentThemeAdapter::ApplyProductTheme(Product, hosted_ ? this : nullptr);
        if (docks_ && docks_->property("hc.videoTabs").toBool()) ApplyVideoTabFonts(docks_, true);
        if (!Loaded) { ShowShellError(tr("설정을 읽지 못했습니다: %1\n%2").arg(QDir::toNativeSeparators(settingsPath_), Error)); return; }
        closeViewerOnEscape_ = Root["documentViews"].toObject()["common"].toObject()["closeViewerOnEscape"].toBool(hc::defaults::edit::ViewValue("common/closeViewerOnEscape").toBool());
        if (viewerEscape_) viewerEscape_->setEnabled(closeViewerOnEscape_);
        const auto Chrome = Root["appearance"].toObject()["documentWorkspace"].toObject();
        // The EPUB editor's saved panel layout changes while dragging and never needs a reload.
        auto Views = Root.value("documentViews").toObject(); auto EpubEditor = Views["epubEditor"].toObject(); EpubEditor.remove("layout"); Views["epubEditor"] = EpubEditor;
        const auto VideoSettings = Product["general"].toObject()["videoPlayer"].toObject();
        const auto Shortcuts = Product["shortcuts"].toObject();
        const QJsonObject Relevant{{"documentViews", Views}, {"chrome", Chrome}, {"video", VideoSettings}, {"shortcuts", Shortcuts}};
        if (Relevant == appliedPreferences_) return;
        appliedPreferences_ = Relevant;
        for (auto* Video : findChildren<VideoDocument*>()) Video->Configure(VideoSettings, Shortcuts);
        if (searchPanel_) {
            const auto Location = searchLocation();
            // A closed panel stays closed and opens at the new place next time.
            if (searchPanel_->property("configuredLocation").toString() != Location) {
                searchPanel_->setProperty("configuredLocation", Location);
                if (searchPanel_->isVisible()) placeSearch(Location);
            }
        }
        if (externalWatcher_) externalWatcher_->reloadSettings();
        if (!Chrome.isEmpty() && !ApplyChromeSettings(Chrome)) ShowShellError(tr("문서 표시 설정이 올바르지 않습니다."));
        ComicDirection::Instance().ApplyDefault(Views["imageView"].toObject()["comic"].toObject()["rtl"].toBool(
            hc::defaults::edit::ViewValue("imageView/comic/rtl").toBool()));
        const bool Cover = Views["imageView"].toObject()["comic"].toObject()["coverAlone"].toBool(hc::defaults::edit::ViewValue("imageView/comic/coverAlone").toBool());
        ImageUpscaleSettings::Instance().Reload();
        ReloadImageAdjustmentPresets();
        const bool ShowWatermark=Views["imageView"].toObject()["watermark"].toObject()["showTool"].toBool(true);
        for (auto *Reader : findChildren<ImageReadingView*>()) {
            if (Reader->State()["cover"].toBool()!=Cover) Reader->SetCover(Cover);
            Reader->SetWatermarkToolVisible(ShowWatermark);
        }
        for (auto* View : findChildren<QTextView*>()) View->ReloadPreferences();
        for(auto* Markdown:findChildren<MarkdownDocumentView*>())Markdown->ReloadPreferences();
        for(auto* Rst:findChildren<RstDocumentView*>())Rst->ReloadPreferences();
        // 설정 › SQLite › 열기: 확장자가 달라도 머리가 SQLite 면 SQLite 로(다음에 여는 파일부터).
        hc::sqlite::SetHeaderSniffing(Views["sqlite"].toObject()["open"].toObject()["sniffHeader"].toBool(hc::defaults::edit::ViewValue("sqlite/open/sniffHeader").toBool()));
        for(auto* Pane:findChildren<DocumentViewPane*>())Pane->ReloadSqlitePreferences();
        // Root is already loaded; editors apply it without reading the file again.
        for(auto* Source:findChildren<EpubSourceEditor*>())Source->ApplyValidationSettings(Root["documentViews"].toObject()["epubEditor"].toObject());
        for(const auto& Tab:documents_)Tab->pane_->SetEpubRecoveryEnabled(Root["documentViews"].toObject()["textView"].toObject()["recoveryEnabled"].toBool(hc::defaults::edit::ViewValue("textView/recoveryEnabled").toBool()));
        const auto Bindings = Root["documentViews"].toObject()["shortcuts"].toObject()["bindings"].toObject();
        const auto ShortcutError = shortcutRouter_->Apply(Bindings);
        EpubProcessView::SetDefaultBindings(settingsPath_, Bindings);
        for(auto* Epub:findChildren<EpubProcessView*>())Epub->ReaderAction("bindings",Bindings);
        for(const auto& Tab:documents_)Tab->pane_->SetShortcutBindings(shortcutRouter_->Bindings());
        if (!ShortcutError.isEmpty()) ShowShellError(tr("단축키 설정 오류 · 기본값을 사용합니다: %1").arg(ShortcutError));
        else if (const auto Unknown = DocumentShortcutRegistry::Unknown(Bindings); !Unknown.isEmpty())
            ShowShellError(tr("지원하지 않는 단축키 항목을 보존했습니다: %1").arg(Unknown.join(", ")));
        applyExplorerPreferences();
    }
    QJsonObject DocumentWorkspaceWidget::OpenArchiveDraftCopy(const QString& Directory)
    {
        if (closingWorkspace_) return Error("document-workspace-closing");
        // The copy opens like a recovered document: never the archive itself, and Save As starts
        // from the file's own name.
        const auto Content = recovery::ArchiveDraftContent(Directory);
        if (Content.isEmpty() || !QFileInfo(Content).isFile()) return Error("archive-draft-read");
        const auto Suffix = QFileInfo(Content).suffix();
        const auto Copy = recoveryRoot_ + "/restored-" + QUuid::createUuid().toString(QUuid::Id128) + (Suffix.isEmpty() ? QString{} : "." + Suffix);
        if (!QDir().mkpath(recoveryRoot_) || !QFile::copy(Content, Copy)) return Error("archive-draft-read");
        const auto Reply = open(Copy, false, {}, false, {}, tr("복구 · %1").arg(QFileInfo(Content).fileName()));
        auto Tab = find(Reply["documentId"].toString());
        if (!Tab) { QFile::remove(Copy); return Reply.contains("error") ? Reply : Error("archive-draft-open"); }
        Tab->temporarySource_ = Copy; Tab->originalAuthority_ = false; Tab->originalSave_ = false; Tab->recovered_ = true;
        Tab->suggestedSavePath_ = QFileInfo(Content).fileName();
        return Reply;
    }
    QJsonObject DocumentWorkspaceWidget::openEpubRecovery(const QString& Path)
    {
        if(hosted_ || closingWorkspace_)return Error("epub-draft-editor-required");
        const auto Root=EpubSourceEditor::RecoveryDirectory(),Folder=QDir(Root).filePath("sources");
        const auto Copy=QDir(Folder).filePath("restored-"+QUuid::createUuid().toString(QUuid::Id128)+".epub");
        auto* Watcher=new QFutureWatcher<epub::DraftRead>(this);++recoveryWorkers_;
        connect(Watcher,&QFutureWatcherBase::finished,this,[this,Watcher,Path,Copy]{
            const auto Result=Watcher->result();Watcher->deleteLater();--recoveryWorkers_;
            if(closingWorkspace_){QFile::remove(Copy);tryFinishClose();return;}
            if(!Result){ShowShellError(tr("초안을 복원하지 못했습니다: %1 · 초안 파일은 유지됩니다.").arg(Result.error_));return;}
            const auto Reply=open(Copy,false,{},false,{},tr("복구 초안 · %1").arg(QFileInfo(Result.snapshot_.sourcePath_).fileName()));
            auto Tab=find(Reply["documentId"].toString());if(!Tab){QFile::remove(Copy);ShowShellError(Reply["error"].toString());return;}
            Tab->temporarySource_=Copy;Tab->originalAuthority_=false;Tab->originalSave_=false;Tab->recovered_=true;
            Tab->suggestedSavePath_=Result.snapshot_.sourcePath_;
            auto* Timer=new QTimer(this);Timer->setInterval(100);auto Elapsed=std::make_shared<QElapsedTimer>();
            connect(Timer,&QTimer::timeout,this,[this,Timer,Elapsed,Id=Tab->id_,Path]{
                auto Current=find(Id);if(!Current || closingWorkspace_ || (Elapsed->isValid() && Elapsed->elapsed()>60000)){Timer->stop();Timer->deleteLater();return;}
                if(Current->loading_)return;
                if(!Current->pane_->IsEpub()){Timer->stop();Timer->deleteLater();ShowShellError(tr("보관된 EPUB을 열지 못했습니다. 초안 파일은 유지됩니다."));return;}
                // Opening a recovery entry also starts in reader mode. Only the
                // EPUB Edit action authorizes entering the source editor.
                if(!Current->pane_->IsEpubEditing())return;
                if(!Elapsed->isValid())Elapsed->start();
                if(!Current->pane_->CanEditEpub())return;
                Current->pane_->Execute({{"action","epub.edit.recover"},{"path",Path}});Timer->stop();Timer->deleteLater();
            });Timer->start();update();
        });
        Watcher->setFuture(QtConcurrent::run([Root,Path,Copy,Folder]{
            auto Result=epub::DraftStore::Read(Root,Path);if(Result){epub::EditModel Model;if(!Model.Load(Result.snapshot_.original_))Result.error_=Model.Error();
                else if(QFileInfo(Folder).isSymLink() || !QDir().mkpath(Folder) || !StoreCopy(Copy,Result.snapshot_.original_))Result.error_="epub-draft-copy-write";}
            return Result;
        }));
        return {{"accepted",true}};
    }
    QJsonObject DocumentWorkspaceWidget::newDocument(NewDocumentKind Kind)
    {
        if (hotExitClosing_) return Error("document-hotexit-closing");
        if (Kind == NewDocumentKind::Image) {
            AppSettings Settings; NewImageSpec Spec;
            Spec.width_ = Settings.value("common/newImageWidth").toInt(); Spec.height_ = Settings.value("common/newImageHeight").toInt();
            Spec.background_ = Settings.value("common/newImageBackground").toString();
            return newImage(Spec);
        }
        if (Kind == NewDocumentKind::Hwpx) {
            if (hosted_) {
                if (!editRequest_.isEmpty()) return Error("document-edit-busy");
                editRequest_ = {{"token", QUuid::createUuid().toString(QUuid::Id128)}, {"format", "hwpx-new"}};
                update();
            } else if (!QProcess::startDetached(QCoreApplication::applicationDirPath() + "/HyperEditor.exe",
                {"--new-hwpx", "--config-dir", QFileInfo(settingsPath_).absolutePath()})) return Error("document-editor-start-failed");
            return {{"accepted", true}};
        }
        if (Kind == NewDocumentKind::Epub) {
            // HyperViewer never edits an EPUB: like "편집", the host starts HyperEditor (--new-epub).
            if (hosted_) {
                if (!editRequest_.isEmpty()) return Error("document-edit-busy");
                editRequest_ = {{"token", QUuid::createUuid().toString(QUuid::Id128)}, {"format", "epub-new"}, {"appearance", epubui::EditorAppearance()}};
                update(); return {{"accepted", true}};
            }
            ShowNewEpubDialog(); return {{"accepted", true}};
        }
        if (Kind == NewDocumentKind::SphinxProject) {
            // conf.py 와 index.rst 는 제품이 직접 쓴다. HyperViewer 에서도 만들고 index.rst 를 그 창에서 연다.
            if ((!hosted_ && documents_.size() >= 16) || (!tabbed_ && !documents_.empty())) return Error("document-workspace-limit");
            showNewSphinxProjectDialog(); return {{"accepted", true}};
        }
        if ((!hosted_ && documents_.size() >= 16) || (!tabbed_ && !documents_.empty())) return Error("document-workspace-limit");
        if (Kind == NewDocumentKind::Sqlite) {
            if (property("hc.quickPreview").toBool() || closingWorkspace_) return Error("document-edit-unavailable");
            showNewSqliteDialog();
            return {{"accepted", true}};
        }
        const bool Markdown = Kind == NewDocumentKind::Markdown, Rst = Kind == NewDocumentKind::Rst;
        // The GUID only keeps recovery files apart; the tab shows "새 문서 N" (documentName()).
        const auto Path = recoveryRoot_ + "/untitled-" + QUuid::createUuid().toString(QUuid::Id128) + (Markdown ? ".md" : Rst ? ".rst" : ".txt");
        if (!QDir().mkpath(recoveryRoot_) || !StoreCopy(Path, {})) return Error("document-new-file-failed");
        const auto Reply = open(Path, false, {}, false, {}, {}, {}, UntitledKind::Text);
        if (auto Tab = find(Reply["documentId"].toString())) {
            // HyperViewer's default Markdown view (preview) would show an empty page: a new one starts in source.
            if ((Markdown || Rst) && hosted_) { RecentDocument Start; Start.markdownView_ = QStringLiteral("source"); Tab->restore_ = Start; }
            update();
        } else QFile::remove(Path);
        return Reply;
    }
    void DocumentWorkspaceWidget::showNewSphinxProjectDialog()
    {
        if (hotExitClosing_) return;
        if (auto* Open = findChild<NewSphinxProjectDialog*>(QString(), Qt::FindDirectChildrenOnly)) { Open->raise(); Open->activateWindow(); return; }
        AppSettings Settings;
        QString Folder;
        if (auto Tab = active(); Tab && Tab->originalAuthority_ && Tab->temporarySource_.isEmpty() && !Tab->broker_ && QFileInfo(Tab->path_).isAbsolute())
            Folder = QFileInfo(Tab->path_).absolutePath();
        if (Folder.isEmpty() || !QFileInfo(Folder).isDir()) Folder = Settings.value("common/newSphinxFolder").toString();
        if (Folder.isEmpty() || !QFileInfo(Folder).isDir()) Folder = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
        NewSphinxProjectDialog::Options Options;
        Options.directory_ = Folder; Options.author_ = Settings.value("common/newSphinxAuthor").toString();
        if (auto* Command = findChild<QAction*>("newDocument", Qt::FindDirectChildrenOnly)) Options.repeatKey_ = Command->shortcut();
        auto* Dialog = new NewSphinxProjectDialog(this, Options);
        Dialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(Dialog, &NewSphinxProjectDialog::Created, this, [this](const QString& Index, const SphinxProjectSpec& Spec) {
            AppSettings Remember;
            Remember.setValue("common/newSphinxFolder", Spec.directory_); Remember.setValue("common/newSphinxAuthor", Spec.author_); Remember.sync();
            const auto Result = open(Index, false, {}, false);
            if (Result.contains("error")) ShowShellError(Message(Result["error"].toString()));
        });
        Dialog->open();
    }
    bool DocumentWorkspaceWidget::inHostPreview() const { return hosted_ && property("hc.quickPreview").toBool(); }
    QJsonArray DocumentWorkspaceWidget::hostKeys() const
    {
        const auto Tab = active();
        if (!inHostPreview() || !Tab || Tab->loading_) return {};
        using Keys = QList<QPair<QString, QString>>;
        // Markdown 과 reST 도 텍스트로 읽은 문서라 보기 이름만으로는 갈리지 않는다.
        const auto View = Tab->pane_->IsRst() ? QStringLiteral("rst") : Tab->pane_->IsMarkdown() ? QStringLiteral("markdown") : Tab->pane_->ViewId();
        Keys Items = View == "text" ? Keys{{"file.save", tr("저장")}, {"text.find", tr("찾기")}, {"text.replace", tr("바꾸기")}, {"text.goToLine", tr("줄 이동")}, {"text.wordWrap", tr("줄바꿈")}}
            : View == "markdown" ? Keys{{"file.save", tr("저장")}, {"markdown.toggleSource", tr("소스 ↔ 미리보기")}, {"markdown.focusOtherPane", tr("반대쪽으로")}, {"markdown.toggleToc", tr("개요")}, {"text.find", tr("찾기")}}
            : View == "rst" ? Keys{{"file.save", tr("저장")}, {"rst.toggleSource", tr("소스 ↔ 미리보기")}, {"rst.focusOtherPane", tr("반대쪽으로")}, {"rst.toggleProblems", tr("진단")}, {"rst.rebuild", tr("다시 빌드")}}
            : View == "epub" ? Keys{{"epub.previous", tr("이전 화면")}, {"epub.next", tr("다음 화면")}, {"epub.next-chapter", tr("다음 장")}, {"epub.focus-toc", tr("목차")}, {"epub.bookmark-add", tr("책갈피")}}
            : View == "pdf" ? Keys{{"pdf.pagePrevious", tr("이전 쪽")}, {"pdf.pageNext", tr("다음 쪽")}, {"pdf.goToPage", tr("쪽으로 이동")}, {"pdf.find", tr("찾기")}, {"pdf.findNext", tr("다음 결과")}}
            : View == "image" ? Keys{{"image.previous", tr("이전")}, {"image.next", tr("다음")}} : Keys{};
        if (Tab->pane_->HasBook()) {
            Items.append(QPair<QString, QString>{"image.volumePrevious", tr("이전 권")});
            Items.append(QPair<QString, QString>{"image.volumeNext", tr("다음 권")});
            if (View == "image") Items += Keys{{"image.bookmarkSave", tr("책갈피")}, {"image.singlePage", tr("한 쪽")},
                {"image.webtoon", tr("웹툰")}, {"image.comicRTL", tr("두 쪽 오른쪽부터")}, {"image.comicLTR", tr("두 쪽 왼쪽부터")},
                {"image.left", tr("왼쪽으로 넘기기")}, {"image.right", tr("오른쪽으로 넘기기")}, {"image.fullscreen", tr("전체 화면")}};
        }
        const auto Bindings = shortcutRouter_->Bindings();
        QJsonArray Result;
        for (const auto& [Id, Label] : Items)
            if (shortcutRouter_->Find(Id))
                Result.append(QJsonObject{{"id", Id}, {"label", Label},
                    {"key", QKeySequence::fromString(Bindings[Id].toString(), QKeySequence::PortableText).toString(QKeySequence::NativeText)}});
        return Result;
    }
    void DocumentWorkspaceWidget::requestHostFullscreen(bool Enter)
    {
        if (!inHostPreview()) return;
        hostRequest_ = {{"token", hostRequest_["token"].toInt() + 1}, {"enter", Enter}};
        emit StateChanged();
    }
    void DocumentWorkspaceWidget::setHostFullscreen(bool Active, const QString& Key)
    {
        if (!inHostPreview() || hostFullscreen_ == Active) return;
        hostFullscreen_ = Active;
        // Markdown · reST 는 미리보기만 남긴다. 옆 패널과 소스는 나올 때 보기가 되돌린다.
        if (!Active) for (const auto& Item : documents_) if (Item->pane_->IsPreviewOnly()) Item->pane_->SetPreviewOnly(false);
        findChild<ImageFullscreen*>("imageFullscreen")->SetHosted(Active, Key);
        update();
        if (auto Tab = active(); Tab && Active) Tab->pane_->Focus();
    }
    std::optional<ImageFullscreen::Surface> DocumentWorkspaceWidget::fullscreenSurface()
    {
        const auto Tab = active();
        if (!Tab || Tab->pane_->ViewId() == "image") return {};
        auto* Pane = Tab->pane_.data();
        ImageFullscreen::Surface Result;
        Result.title_ = documentName(*Tab) + (Tab->Dirty() ? QStringLiteral(" *") : QString());
        const auto Run = [this](const QString& Id) { return [this, Id] { if (auto Current = active()) Current->pane_->RunViewCommand(Id); }; };
        const auto Add = [&Result](const QString& Icon, const QString& Text, bool Labelled, std::function<void()> Command,
                                   std::optional<bool> Checked = {}, QMenu* Menu = nullptr) {
            Result.tools_.append({Icon, Text, Labelled, std::move(Command), Checked, Menu});
        };
        const auto Divide = [&Result] { ImageFullscreen::Tool Line; Line.separator_ = true; Result.tools_.append(std::move(Line)); };
        const auto Menu = [Pane](const char* Name) { return Pane->findChild<QMenu*>(QString::fromLatin1(Name)); };
        const auto Fields = Pane->StatusFields();
        const auto Field = [&Fields](const char* Id) {
            for (const auto& Item : Fields) if (Item.id_ == QLatin1String(Id)) return Item.text_;
            return QString();
        };
        if (Pane->ViewId() == "pdf") {
            Result.detail_ = Field("page");
            Add("previous", tr("이전 쪽"), false, Run("pdf.pagePrevious"));
            Add("next", tr("다음 쪽"), false, Run("pdf.pageNext"));
            // 목차와 썸네일은 문서를 왼쪽에 남긴 채 열어 두고 본다.
            if (auto* Pdf = Pane->findChild<QPDFView*>())
                Add("pages", tr("썸네일 · 목차 패널"), false, [Pdf = QPointer(Pdf)] { if (Pdf) Pdf->ShowFullscreenSidebar(!Pdf->FullscreenSidebarShown()); }, Pdf->FullscreenSidebarShown());
            Add("search", tr("찾기"), true, Run("pdf.find"));
            Divide();
            Add("spread", Field("pdfLayout").section(QStringLiteral(" · "), 0, 0), true, {}, {}, Menu("pdfLayoutMenu"));
            const auto Zoom = Field("zoom");
            Add({}, Zoom.contains(QStringLiteral(" · ")) ? Zoom.section(QStringLiteral(" · "), 1) : Zoom, true, {}, {}, Menu("pdfFitMenu"));
            Add("minus", tr("축소"), false, Run("view.zoomOut"));
            Add("plus", tr("확대"), false, Run("view.zoomIn"));
        } else if (Pane->HasPreview()) {
            Result.floating_ = true;
            Result.detail_ = Field("heading").section(QStringLiteral(" · "), 0, -2);
            const auto Prefix = Pane->IsRst() ? QStringLiteral("rst.") : QStringLiteral("markdown.");
            if (!outlineMenu_) {
                // 개요 도크는 전체 화면에서 숨는다. 같은 항목을 메뉴로 보인다.
                outlineMenu_ = new QMenu(this); outlineMenu_->setObjectName("fullscreenOutlineMenu");
                connect(outlineMenu_, &QMenu::aboutToShow, this, [this] {
                    outlineMenu_->clear();
                    const auto Current = active();
                    QPointer<QTreeView> View = Current ? Current->pane_->OutlineView() : nullptr;
                    const auto Fill = [this, View](auto&& Self, const QModelIndex& Parent, int Depth) -> void {
                        for (int Row = 0; Row < View->model()->rowCount(Parent) && outlineMenu_->actions().size() < 200; ++Row) {
                            const QPersistentModelIndex Index = View->model()->index(Row, 0, Parent);
                            auto* Item = outlineMenu_->addAction(QString(Depth * 4, QLatin1Char(' ')) + Index.data().toString().replace('&', QStringLiteral("&&")));
                            connect(Item, &QAction::triggered, View, [View, Index] { if (View && Index.isValid()) emit View->clicked(Index); });
                            Self(Self, Index, Depth + 1);
                        }
                    };
                    if (View && View->model()) Fill(Fill, {}, 0);
                    if (outlineMenu_->isEmpty()) outlineMenu_->addAction(tr("이 문서에는 개요가 없습니다."))->setEnabled(false);
                });
            }
            Add("toc-toggle", tr("개요"), false, {}, {}, outlineMenu_);
            Add("search", tr("찾기"), true, Run(Prefix + "find"));
            Add("minus", tr("축소"), false, Run(Prefix + "zoomOut"));
            Add("plus", tr("확대"), false, Run(Prefix + "zoomIn"));
        } else if (Pane->IsEpub()) {
            Result.floating_ = !Pane->IsEpubEditing(); Result.status_ = true;
            if (!Fields.isEmpty()) Result.detail_ = Fields.first().text_;
            const auto Reader = [this](const QString& Action) { return [this, Action] { if (auto Current = active()) Current->pane_->Execute({{"action", "epub.reader." + Action}}); }; };
            if (!Pane->IsEpubEditing()) {
                Add("previous", tr("이전 화면"), false, Reader("previous"));
                Add("next", tr("다음 화면"), false, Reader("next"));
                Add("toc-toggle", tr("목차"), false, Reader("toggle-toc"));
                Add("search", tr("검색"), true, Reader("toggle-search"));
                Add("bookmark", tr("책갈피"), false, Reader("toggle-bookmarks"));
                Add("font", tr("읽기 설정"), true, Reader("toggle-settings"));
            }
        } else if (auto* Text = Pane->findChild<QTextView*>()) {
            Result.status_ = true;
            Result.detail_ = Tab->Dirty() ? tr("저장 안 됨") : Text->isReadOnly() ? tr("읽기 전용") : QString();
            const auto Trigger = [this](const char* Name) { return [this, Name] { if (auto* Action = findChild<QAction*>(QString::fromLatin1(Name))) Action->trigger(); }; };
            Add("save", tr("저장"), false, Trigger("saveDocument"));
            Add("search", tr("찾기"), true, Trigger("text.find"));
            Add("word-wrap", tr("자동 줄바꿈"), false, Trigger("text.wordWrap"), Text->isWordWrapEnabled());
            // 같은 이름의 동작은 단축키만 받아 켜짐을 모른다. 편집기에 묻는다.
            Add("minimap", tr("미니맵"), false, Trigger("text.minimap"), Text->IsMinimapEnabled());
        }
        return Result;
    }
    void DocumentWorkspaceWidget::togglePreviewFullscreen()
    {
        if (inHostPreview()) { requestHostFullscreen(!hostFullscreen_); return; }
        auto* Root = window(); const auto Tab = active();
        if (previewFullscreen_) {
            previewFullscreen_ = false;
            for (const auto& Item : documents_) if (Item->pane_->IsPreviewOnly()) Item->pane_->SetPreviewOnly(false);
            for (const auto& Widget : std::exchange(previewHidden_, {})) if (Widget) Widget->show();
            restoreFullscreenFrames();
            chrome_->SetSuppressed(false);
            // 전체 화면인 채 닫아도 다음 실행은 보통 창이다: 들어가기 직전의 자리로 돌아간다.
            Root->showNormal(); if (epubWasMaximized_) Root->showMaximized(); else hc::ui::SetWindowGeometryInWorkArea(*Root, epubWindowGeometry_);
            fm::ui::ToolTip::hideText();
        } else {
            if (!Tab || Tab->loading_ || !Tab->pane_->HasPreview() || epubFullscreen_ || findChild<ImageFullscreen*>("imageFullscreen")->Active()) return;
            epubWasMaximized_ = Root->isMaximized(); epubWindowGeometry_ = Root->isMaximized() ? Root->normalGeometry() : Root->geometry();
            previewFullscreen_ = true;
            // 제목 표시줄 · 메뉴 · 도구모음 · 탭 · 상태 표시줄을 감춘다. 개요 · 소스 · 진단 패널은 보기가 감춘다.
            chrome_->SetSuppressed(true);
            // 도구 창 · 다른 묶음은 문서 도크만 남기고 감춘다(보이는 것만, 나올 때 되돌림).
            for (const auto* Name : {"documentWindowChrome", "documentStatusRow"})
                if (auto* Widget = findChild<QWidget*>(Name, Qt::FindDirectChildrenOnly); Widget && !Widget->isHidden()) {
                    previewHidden_.append(Widget); Widget->hide();
                }
            hideFullscreenDocks(previewHidden_);
            Tab->pane_->SetPreviewOnly(true);
            Root->showFullScreen();
            // 들어갈 때 잠깐 뜨는 안내: 2초 뒤 사라진다.
            QTimer::singleShot(150, this, [this] {
                if (!previewFullscreen_) return;
                const auto Area = window()->geometry();
                fm::ui::ToolTip::showText(QPoint(Area.center().x() - 120, Area.top() + 28), tr("미리보기 전체 화면 · 나가기 Esc 또는 F11"), this);
                QTimer::singleShot(2000, this, [] { fm::ui::ToolTip::hideText(); });
            });
        }
        if (auto Current = active()) Current->pane_->Focus();
        update();
    }
    void DocumentWorkspaceWidget::requestNewDocument(QWidget* Anchor, bool ImagePage)
    {
        if (hotExitClosing_) return;
        Q_UNUSED(Anchor);
        // file.new again while a dialog is open (normally the dialog sees the key first): make the selected kind.
        // A dialog that already chose is only waiting for deleteLater(): open a new one.
        if (chooser_ && chooser_->isVisible()) { chooser_->ActivateCurrent(); return; }
        if (imageDialog_ && imageDialog_->isVisible()) { imageDialog_->ActivateCurrent(); return; }
        AppSettings Settings;
        QKeySequence Repeat;
        if (auto* Command = findChild<QAction*>("newDocument", Qt::FindDirectChildrenOnly)) Repeat = Command->shortcut();
        if (ImagePage) { showNewImageDialog(); return; }
        const auto Mode = Settings.value("common/newDocumentAction").toString();
        if (Mode == "text" || Mode == "markdown" || Mode == "rst") {
            const auto Result = newDocument(Mode == "markdown" ? NewDocumentKind::Markdown : Mode == "rst" ? NewDocumentKind::Rst : NewDocumentKind::Text);
            if (Result.contains("error")) ShowShellError(Message(Result["error"].toString()));
            return;
        }
        // The product dialog frame, centred on this window like the other editor dialogs. open(): never block the host pump.
        NewDocumentChooser::Options Options;
        Options.initial_ = NewDocumentKindFrom(Settings.value("common/newDocumentLastKind").toString());
        Options.viewer_ = hosted_; Options.repeatKey_ = Repeat;
        Options.offerSqlite_ = !property("hc.quickPreview").toBool();
        Options.nextDocument_ = nextUntitledNumber(false); Options.nextImage_ = nextUntitledNumber(true);
        chooser_ = new NewDocumentChooser(this, Options);
        connect(chooser_, &NewDocumentChooser::Chosen, this, [this](NewDocumentKind Kind) {
            AppSettings Remember; Remember.setValue("common/newDocumentLastKind", NewDocumentKindId(Kind)); Remember.sync();
            // An image continues in its own dialog, after this one has gone.
            if (Kind == NewDocumentKind::Image) { QTimer::singleShot(0, this, [this] { showNewImageDialog(); }); return; }
            const auto Result = newDocument(Kind);
            if (Result.contains("error")) ShowShellError(Message(Result["error"].toString()));
        });
        chooser_->open();
    }
    void DocumentWorkspaceWidget::showNewSqliteDialog()
    {
        if (auto* Open = findChild<NewSqliteDialog*>(QString(), Qt::FindDirectChildrenOnly); Open && Open->isVisible()) {
            Open->raise(); Open->activateWindow(); return;
        }
        AppSettings Settings;
        QString Folder;
        if (auto Tab = active(); Tab && Tab->originalAuthority_ && Tab->temporarySource_.isEmpty() && !Tab->broker_ && QFileInfo(Tab->path_).isAbsolute())
            Folder = QFileInfo(Tab->path_).absolutePath();
        if (!QFileInfo(Folder).isDir()) Folder = workspaceRoot_;
        if (!QFileInfo(Folder).isDir()) Folder = Settings.value("common/lastSaveFolder").toString();
        if (!QFileInfo(Folder).isDir()) Folder = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
        const auto Format = Settings.value("sqlite/see/keyFormat").toString();
        const auto Profile = QFileInfo(Settings.fileName()).absolutePath();
        auto* Dialog = new NewSqliteDialog(this, Folder,
            Format == "hexkey" ? sqlite::KeyFormat::Hex : Format == "key" ? sqlite::KeyFormat::Raw : sqlite::KeyFormat::Text,
            Settings.value("sqlite/see/saveByDefault").toBool());
        connect(Dialog, &NewSqliteDialog::Requested, this, [this, Dialog, Profile](const NewSqliteRequest& Request) {
            sqliteCreating_ = true;
            auto* Watcher = new QFutureWatcher<NewSqliteResult>(this);
            connect(Watcher, &QFutureWatcherBase::finished, this, [this, Dialog, Watcher, Request] {
                const auto Result = Watcher->result();
                Watcher->deleteLater();
                sqliteCreating_ = false;
                if (closingWorkspace_ || hotExitClosing_) {
                    Dialog->done(QDialog::Rejected);
                    tryFinishClose();
                    return;
                }
                if (!Result.error_.isEmpty()) {
                    Dialog->ShowError(tr("데이터베이스를 만들지 못했습니다. %1").arg(Result.error_));
                    return;
                }
                Dialog->done(QDialog::Accepted);
                const auto Reply = open(Request.path_, false, {}, false);
                if (auto Tab = find(Reply["documentId"].toString())) Tab->newSqliteKey_ = Request.key_;
                else ShowShellError(tr("데이터베이스를 만들었습니다. %1").arg(Message(Reply["error"].toString())));
                if (!Result.keySaved_) ShowShellError(tr("데이터베이스를 만들었지만 이 PC에 키를 저장하지 못했습니다."));
            });
            Watcher->setFuture(QtConcurrent::run([Request, Profile] {
                NewSqliteResult Result{CreateSqliteFile(Request)};
                if (Result.error_.isEmpty() && Request.saveKey_)
                    Result.keySaved_ = sqlite::KeyStore(Profile).SaveProtected(Request.path_, Request.key_);
                return Result;
            }));
        });
        Dialog->open();
    }
    void DocumentWorkspaceWidget::showNewImageDialog()
    {
        if (hotExitClosing_ || (imageDialog_ && imageDialog_->isVisible())) return;
        AppSettings Settings;
        NewImageDialog::Options Options;
        Options.nextImage_ = nextUntitledNumber(true);
        Options.lastImage_.preset_ = Settings.value("common/newImagePreset").toString();
        Options.lastImage_.width_ = Settings.value("common/newImageWidth").toInt();
        Options.lastImage_.height_ = Settings.value("common/newImageHeight").toInt();
        Options.lastImage_.background_ = Settings.value("common/newImageBackground").toString();
        if (auto* Command = findChild<QAction*>("newDocument", Qt::FindDirectChildrenOnly)) Options.repeatKey_ = Command->shortcut();
        // A restricted HyperViewer reads the clipboard through the host broker: no clipboard item there.
        if (!clipboardBroker_) if (const auto* Mime = QGuiApplication::clipboard()->mimeData(); Mime && Mime->hasImage())
            if (const auto Image = qvariant_cast<QImage>(Mime->imageData()); !Image.isNull()) Options.clipboardSize_ = Image.size();
        imageDialog_ = new NewImageDialog(this, Options);
        connect(imageDialog_, &NewImageDialog::ImageChosen, this, [this](const NewImageSpec& Spec) {
            AppSettings Remember; Remember.setValue("common/newDocumentLastKind", "image");
            Remember.setValue("common/newImageBackground", Spec.background_);
            if (!Spec.clipboard_) {
                Remember.setValue("common/newImagePreset", Spec.preset_);
                if (Spec.preset_ == "custom") { Remember.setValue("common/newImageWidth", Spec.width_); Remember.setValue("common/newImageHeight", Spec.height_); }
            }
            Remember.sync();
            const auto Result = newImage(Spec);
            if (Result.contains("error") && shellError_.isEmpty()) ShowShellError(Message(Result["error"].toString()));
        });
        imageDialog_->open();
    }
    QJsonObject DocumentWorkspaceWidget::newImage(const NewImageSpec& Spec)
    {
        if (hotExitClosing_) return Error("document-hotexit-closing");
        if ((!hosted_ && documents_.size() >= 16) || (!tabbed_ && !documents_.empty())) return Error("document-workspace-limit");
        QImage Clip;
        if (Spec.clipboard_ && !clipboardBroker_) if (const auto* Mime = QGuiApplication::clipboard()->mimeData(); Mime && Mime->hasImage())
            Clip = qvariant_cast<QImage>(Mime->imageData());
        if (Spec.clipboard_ && Clip.isNull()) { ShowShellError(tr("클립보드에 이미지가 없습니다.")); return Error("document-new-image-clipboard"); }
        const QSize Size = Clip.isNull() ? QSize(Spec.width_, Spec.height_) : Clip.size();
        if (const auto Problem = NewImageError(Size.width(), Size.height()); !Problem.isEmpty()) { ShowShellError(Problem); return Error("document-new-image-size"); }
        QImage Image(Size, QImage::Format_ARGB32_Premultiplied);
        if (Image.isNull()) { ShowShellError(tr("새 이미지를 만들 메모리가 부족합니다.")); return Error("document-new-image-memory"); }
        Image.fill(Spec.background_ == "clear" ? QColor(Qt::transparent) : Spec.background_ == "black" ? QColor(Qt::black) : QColor(Qt::white));
        if (!Clip.isNull()) { QPainter Painter(&Image); Painter.drawImage(0, 0, Clip); }
        else if (Spec.background_ != "clear") Image = Image.convertToFormat(QImage::Format_RGB32);
        const int DotsPerMeter = qRound(qMax(1, Spec.dotsPerInch_) / 0.0254);
        Image.setDotsPerMeterX(DotsPerMeter); Image.setDotsPerMeterY(DotsPerMeter);
        QByteArray Bytes; QBuffer Buffer(&Bytes); Buffer.open(QIODevice::WriteOnly);
        const auto Path = recoveryRoot_ + "/untitled-" + QUuid::createUuid().toString(QUuid::Id128) + ".png";
        if (!Image.save(&Buffer, "PNG") || !QDir().mkpath(recoveryRoot_) || !StoreCopy(Path, Bytes)) { ShowShellError(tr("새 이미지를 만들지 못했습니다.")); return Error("document-new-file-failed"); }
        const auto Reply = open(Path, false, {}, false, {}, {}, {}, UntitledKind::Image);
        if (!find(Reply["documentId"].toString())) QFile::remove(Path);
        return Reply;
    }
    void DocumentWorkspaceWidget::ShowNewEpubDialog(bool CloseWhenCancelled)
    {
        if (hosted_ || hotExitClosing_) return;
        if (epubCreating_) { ShowShellError(tr("새 EPUB을 만드는 중입니다.")); return; }
        if (documents_.size() >= 16 || (!tabbed_ && !documents_.empty())) { ShowShellError(Message("document-workspace-limit")); return; }
        if (auto* Open = findChild<NewEpubDialog*>(QString(), Qt::FindDirectChildrenOnly)) { Open->raise(); Open->activateWindow(); return; }
        AppSettings Settings;
        QString Folder;
        if (auto Tab = active(); Tab && Tab->originalAuthority_ && Tab->temporarySource_.isEmpty() && !Tab->broker_ && QFileInfo(Tab->path_).isAbsolute())
            Folder = QFileInfo(Tab->path_).absolutePath();
        if (Folder.isEmpty() || !QFileInfo(Folder).isDir()) Folder = Settings.value("common/newEpubFolder").toString();
        if (Folder.isEmpty() || !QFileInfo(Folder).isDir()) Folder = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
        const auto Language = QLocale().name().section('_', 0, 0);
        auto* Dialog = new NewEpubDialog(this, Folder, Settings.value("common/newEpubCreator").toString(), Language.isEmpty() ? QStringLiteral("ko") : Language);
        connect(Dialog, &NewEpubDialog::Requested, this, [this, CloseWhenCancelled](const NewEpubRequest& Request) { createEpub(Request, CloseWhenCancelled); });
        if (CloseWhenCancelled) connect(Dialog, &QDialog::rejected, this, [this] { if (documents_.empty() && !epubCreating_) QTimer::singleShot(0, this, [this] { close(); }); });
        Dialog->open();
    }
    void DocumentWorkspaceWidget::createEpub(const NewEpubRequest& Request, bool CloseWhenCancelled)
    {
        epubCreating_ = true; update();
        using Created = std::pair<epub::EditOutput, QString>;
        auto* Watcher = new QFutureWatcher<Created>(this);
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Request, CloseWhenCancelled] {
            const auto Result = Watcher->result(); Watcher->deleteLater(); epubCreating_ = false;
            if (Result.second.isEmpty()) {
                AppSettings Settings;
                Settings.setValue("common/newEpubFolder", QFileInfo(Request.path_).absolutePath());
                Settings.setValue("common/newEpubCreator", Request.book_.creator_); Settings.sync();
                // The caret goes into the first chapter's empty paragraph.
                const auto Chapter = Result.first.prepared_ ? QString::fromUtf8(Result.first.prepared_->Read(QString::fromLatin1(epub::NewBookFirstChapter))) : QString{};
                const auto At = Chapter.indexOf(QStringLiteral("<p></p>"));
                const auto Reply = OpenForEpubEdit(Request.path_, {}, -1, QString::fromLatin1(epub::NewBookFirstChapter), At < 0 ? -1 : int(At) + 3);
                if (Reply.contains("error")) ShowShellError(Message(Reply["error"].toString()));
                update(); return;
            }
            // D5: the dialog closed before writing; a failure brings it back with the same values.
            const bool Exists = Result.second == "exists";
            auto* Dialog = new NewEpubDialog(this, QFileInfo(Request.path_).absolutePath(), Request.book_.creator_, Request.book_.language_);
            connect(Dialog, &NewEpubDialog::Requested, this, [this, CloseWhenCancelled](const NewEpubRequest& Next) { createEpub(Next, CloseWhenCancelled); });
            if (CloseWhenCancelled) connect(Dialog, &QDialog::rejected, this, [this] { if (documents_.empty()) QTimer::singleShot(0, this, [this] { close(); }); });
            Dialog->Restore(Request, Exists ? QString{} : tr("EPUB을 만들지 못했습니다. (%1)").arg(Result.second), Exists);
            Dialog->open(); update();
        });
        Watcher->setFuture(QtConcurrent::run([Request]() -> Created {
            auto Output = epub::CreateBook(Request.book_);
            if (!Output) return {Output, Output.error_ + (Output.location_.isEmpty() ? QString{} : ": " + Output.location_)};
            if (QFileInfo::exists(Request.path_)) return {Output, QStringLiteral("exists")};
            // The product's save path with a "must not exist" expectation: never replaces a file that appeared meanwhile.
            auto Saved = SaveTextFile(Request.path_, Output.bytes_, storage::DestinationExpectation{}, {}, {}, false, true);
            if (!Saved.HasValue()) return {Output, QFileInfo::exists(Request.path_) ? QStringLiteral("exists") : QString::fromStdString(Saved.Failure().code_)};
            return {Output, QString{}};
        }));
    }
    QJsonObject DocumentWorkspaceWidget::OpenForEpubEdit(const QString& Path, const QString& Locator, int Chapter, const QString& Resource, int Position, const QString& DraftPath)
    {
        if (hosted_) return Error("document-edit-unavailable");
        const auto Reply = open(Path, false, {}, false);
        const auto Id = Reply["documentId"].toString();
        if (Id.isEmpty() || Reply.contains("error")) return Reply;
        auto* Timer = new QTimer(this); Timer->setInterval(50);
        auto Elapsed = std::make_shared<QElapsedTimer>(); Elapsed->start();
        auto Begun = std::make_shared<bool>(false);
        connect(Timer, &QTimer::timeout, this, [this, Timer, Elapsed, Begun, Id, Locator, Chapter, Resource, Position, DraftPath] {
            const auto Stop = [Timer] { Timer->stop(); Timer->deleteLater(); };
            auto Tab = find(Id);
            if (!Tab || closingWorkspace_ || Elapsed->elapsed() > 60000) { Stop(); return; }
            if (Tab->loading_) return;
            if (!Tab->error_.isEmpty() || !Tab->pane_->IsEpub()) { Stop(); return; }
            if (!*Begun) {
                *Begun = true;
                const auto Result = Handle({{"action", "epub.edit.begin"}, {"documentId", Id}, {"locator", Locator}, {"chapter", Chapter}});
                if (Result.contains("error")) { ShowShellError(tr("EPUB 편집 모드를 열지 못했습니다: %1").arg(Result["error"].toString())); Stop(); }
                return;
            }
            if (!Tab->pane_->IsEpubEditing() || !Tab->pane_->CanEditEpub() || Tab->pane_->IsBusy()) return;
            if (!DraftPath.isEmpty()) Tab->pane_->Execute({{"action", "epub.edit.recover"}, {"path", DraftPath}});
            else if (!Resource.isEmpty()) {
                Tab->pane_->Execute({{"action", "epub.edit.select"}, {"resource", Resource}});
                if (Position >= 0) Tab->pane_->Execute({{"action", "epub.edit.cursor"}, {"position", Position}});
                if (active() == Tab) Tab->pane_->Focus();
            }
            Stop(); update();
        });
        Timer->start();
        return Reply;
    }
    QString DocumentWorkspaceWidget::documentName(const Tab& Value) const
    {
        if (!Value.recoveredName_.isEmpty()) return Value.recoveredName_;
        if (Value.untitledNumber_ > 0) {
            if (Value.untitledImage_) return tr("새 이미지 %1").arg(Value.untitledNumber_);
            const auto Suffix = QFileInfo(Value.path_).suffix().toLower();
            if (Suffix == "rst" || Suffix == "rest") return tr("새 문서 %1.rst").arg(Value.untitledNumber_);
            return Suffix == "md" || Suffix == "markdown" ? tr("새 문서 %1.md").arg(Value.untitledNumber_) : tr("새 문서 %1").arg(Value.untitledNumber_);
        }
        if (!Value.displayName_.isEmpty()) return Value.displayName_;
        return QFileInfo(Value.path_).fileName();
    }
    QString DocumentWorkspaceWidget::untitledFileName(const Tab& Value) const
    {
        if (Value.untitledImage_) return tr("새 이미지 %1.png").arg(Value.untitledNumber_);
        const auto Suffix = QFileInfo(Value.path_).suffix().toLower();
        if (Suffix == "rst" || Suffix == "rest") return tr("새 문서 %1.rst").arg(Value.untitledNumber_);
        return Suffix == "md" || Suffix == "markdown" ? tr("새 문서 %1.md").arg(Value.untitledNumber_) : tr("새 문서 %1.txt").arg(Value.untitledNumber_);
    }
    int DocumentWorkspaceWidget::nextUntitledNumber(bool Image, int Preferred) const
    {
        QSet<int> Used;
        for (const auto& Tab : documents_) if (!Tab->closed_ && Tab->untitledNumber_ > 0 && Tab->untitledImage_ == Image) Used.insert(Tab->untitledNumber_);
        if (Preferred > 0 && !Used.contains(Preferred)) return Preferred;
        int Number = 1; while (Used.contains(Number)) ++Number;
        return Number;
    }
    void DocumentWorkspaceWidget::nameUntitled(const std::shared_ptr<Tab>& Value, bool Image, int Preferred)
    {
        if (!Value) return;
        Value->untitledNumber_ = 0; Value->untitledImage_ = Image; Value->recoveredName_.clear();
        Value->untitledNumber_ = nextUntitledNumber(Image, Preferred);
    }
    QString DocumentWorkspaceWidget::saveAsStart(const Tab& Value) const
    {
        if (!Value.suggestedSavePath_.isEmpty()) return Value.suggestedSavePath_;
        if (Value.remote_ || Value.temporary_) return CopySavePath(documentName(Value));
        if (Value.temporarySource_.isEmpty()) return Value.path_;
        QString Folder, Name = Value.untitledNumber_ > 0 ? untitledFileName(Value) : QString{};
        if (Value.input_.recoveryOrigin_) {
            const auto Origin = QString::fromStdString(Value.input_.recoveryOrigin_->localPath_);
            if (!Origin.isEmpty() && QFileInfo(Origin).isAbsolute()) {
                if (!Value.viewer_.detached_ && QFileInfo(QFileInfo(Origin).absolutePath()).isDir()) Folder = QFileInfo(Origin).absolutePath();
                if (Name.isEmpty()) Name = QFileInfo(Origin).fileName();
            }
        }
        if (Folder.isEmpty()) Folder = LastSaveFolder();
        if (Name.isEmpty()) Name = documentName(Value);
        if (QFileInfo(Name).suffix().isEmpty()) Name += "." + QFileInfo(Value.path_).suffix();
        return QDir(Folder).filePath(Name);
    }
    QWidget* DocumentWorkspaceWidget::currentPane() const { const auto Tab = active(); return Tab ? Tab->pane_ : nullptr; }
    std::shared_ptr<DocumentWorkspaceWidget::Tab> DocumentWorkspaceWidget::active() const
    { if (!currentDock_) return {}; for (const auto& Tab : documents_) if (Tab->dock_ == currentDock_ && !Tab->closed_) return Tab; return {}; }
    std::shared_ptr<DocumentWorkspaceWidget::Tab> DocumentWorkspaceWidget::tabOf(const fm::dock::DockWidget* Dock) const
    { if (!Dock) return {}; for (const auto& Tab : documents_) if (!Tab->closed_ && (Tab->dock_ == Dock || Tab->previewDock_ == Dock)) return Tab; return {}; }
    std::shared_ptr<DocumentWorkspaceWidget::Tab> DocumentWorkspaceWidget::find(const QString& Id) const
    { for (const auto& Tab : documents_) if (Tab->id_ == Id && !Tab->closed_) return Tab; return {}; }
    void DocumentWorkspaceWidget::activate(const std::shared_ptr<Tab>& Tab)
    {
        if (const auto Previous = active(); Previous && Previous != Tab) releaseFocusFrom(Previous);
        // 묶음에서 앞으로 꺼내고(떠 있는 창이면 그 창을 올린다) 포커스 문서로 삼는다.
        Tab->dock_->setAsCurrentTab();
        if (auto* Floating = Tab->dock_->floatingWindow()) Floating->raise();
        setCurrentDocument(Tab->dock_);
        if (std::exchange(focusReleased_, false) && active() == Tab) Tab->pane_->Focus();
        workspace_.Activate(Tab->id_.toStdString()); update();
    }
    void DocumentWorkspaceWidget::releaseFocusFrom(const std::shared_ptr<Tab>& Tab)
    {
        if (Tab && !Tab->closed_ && Tab->pane_ && Tab->pane_->ReleaseNativeFocus()) focusReleased_ = true;
    }
    bool DocumentWorkspaceWidget::triggerCommand(const QString& Id)
    {
        for (auto* Action : findChildren<QAction*>(Qt::FindDirectChildrenOnly))
            if (Action->property("documentCommandId").toString() == Id || Action->objectName() == Id) {
                if (!Action->isEnabled()) return false;
                Action->trigger(); return true;
            }
        return false;
    }
    void DocumentWorkspaceWidget::runHostCommand(const std::shared_ptr<Tab>& Tab, const QString& Id)
    {
        if (Id.startsWith("hc.")) {
            if (active() == Tab && !Tab->closed_ && !Tab->loading_ && Tab->pane_ && Tab->pane_->HasBook()
                && !QApplication::activeModalWidget() && !QApplication::activePopupWidget() && !(preferences_ && preferences_->isVisible()))
                BookReader::From(Tab->pane_)->HostCommand(Id);
            return;
        }
        // The reader process reports only window shortcuts; anything else from it is ignored.
        if (active() != Tab || Tab->closed_ || DocumentShortcutRegistry::ScopeOf(Id) != QLatin1String("common")
            || QApplication::activeModalWidget() || QApplication::activePopupWidget()) return;
        // The keyboard is still in the reader: take it back so the search field, a dialog or the next tab gets it.
        const bool Released = Tab->pane_->ReleaseNativeFocus();
        const QPointer<DocumentViewPane> Pane = Tab->pane_;
        // A tab the command shows (next tab, closing this one) takes the keyboard.
        focusReleased_ = focusReleased_ || Released;
        triggerCommand(Id);
        focusReleased_ = false;
        // A command that left this book shown and gave the keyboard to nothing else (save, reload) returns it.
        if (!Released || !Pane || active() != Tab || Tab->closed_ || QApplication::activeModalWidget() || QApplication::activePopupWidget()) return;
        auto* Focus = QApplication::focusWidget();
        if (!Focus || Pane->Owns(Focus)) Pane->Focus();
    }
    bool DocumentWorkspaceWidget::SetTabbed(bool Enabled)
    {
        if (!documents_.empty()) return false;
        // Single-document mode: one document, no tab strip, no splitting or floating (open() sets the features).
        tabbed_ = Enabled; return true;
    }
    bool DocumentWorkspaceWidget::ApplyChromeSettings(const QJsonObject& Settings)
    {
        if (Settings.contains("themeMode") && !QStringList{"product", "system", "light", "dark"}.contains(Settings["themeMode"].toString())) return false;
        if (!chrome_->ApplySettings(Settings)) return false;
        // 도킹 배치(도구 창 자리 · 이름 붙인 배치 · 잠금)는 같은 설정에 함께 있다.
        if (Settings.contains("dockLayout") || Settings.contains("dockPerspectives")) restoreDockSettings(Settings);
        if (Settings.contains("themeMode")) DocumentThemeAdapter::SetMode(Settings["themeMode"].toString());
        if (readingFullscreenDocks_) refreshReadingFullscreenDocks();
        return true;
    }
    QJsonObject DocumentWorkspaceWidget::ChromeSettings() const { return chrome_->Settings(); }
    void DocumentWorkspaceWidget::SetClipboardBroker(bool Enabled)
    {
        clipboardBroker_=Enabled;
        for(const auto& Tab:documents_)Tab->pane_->SetClipboardBroker(Enabled);
    }
    void DocumentWorkspaceWidget::ShowShellError(const QString& Message) { shellError_ = Message; update(); }
    bool DocumentWorkspaceWidget::IsIdle() const
    {
        return !sqliteCreating_ && (!searchPanel_ || !searchPanel_->Busy()) && !recoveryWorkers_ && std::none_of(documents_.begin(), documents_.end(), [](const auto& Tab) {
            return Tab->archiveUpdating_ || Tab->loading_ || Tab->navigating_ || Tab->choosingSavePath_ || Tab->saving_ || Tab->composingSave_ || Tab->comparingText_ || Tab->checkpointing_ || !Tab->pendingToken_.isEmpty() || Tab->pane_->IsBusy();
        });
    }
    void DocumentWorkspaceWidget::verifyTextEquality(const std::shared_ptr<Tab>& Tab)
    {
        if (Tab->comparingText_ || Tab->closed_ || !Tab->Dirty() || !Tab->session_->NativeText() || !Tab->session_->SavedNativeText()) return;
        const auto Current = *Tab->session_->NativeText();
        const auto Baseline = *Tab->session_->SavedNativeText();
        if (Current.SameSerializedRoot(Baseline) || !Current.MayEqualSerialized(Baseline)) return;
        const auto State = Tab->session_->Snapshot();
        Tab->comparingText_ = true;
        auto* Watcher = new QFutureWatcher<bool>(this);
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Tab, Watcher, Baseline, State] {
            const bool Equal = Watcher->result(); Watcher->deleteLater(); Tab->comparingText_ = false;
            if (Tab->closed_) return;
            if (!Tab->session_->ResolveTextEquality(State.generation_, State.revision_, Baseline, Equal)) verifyTextEquality(Tab);
            update(); tryFinishClose();
        });
        Watcher->setFuture(QtConcurrent::run([Current, Baseline] { return Current.EqualSerialized(Baseline); }));
    }
    QJsonObject DocumentWorkspaceWidget::open(const QString& Path, bool HostSlot, const QString& SourceToken, bool Broker,
        const QString& RecoveryPath, const QString& DisplayName, QJsonObject ReadPrefix, UntitledKind Untitled,
        bool LocalOriginal, const QString& SessionId)
    {
        if (hotExitClosing_) return Error("document-hotexit-closing");
        const bool Remote = RemotePath(Path);
        if ((!Remote && !QFileInfo(Path).isAbsolute()) || Path.contains(QChar::Null)) return Error("document-open-path");
        viewerRecovery::Session Viewer;
        const bool Network = ReadPrefix.take("networkOriginal").toBool() || QDir::fromNativeSeparators(Path).startsWith("//");
        const bool CopyOnly = ReadPrefix.take("networkCopyOnly").toBool();
        if (CopyOnly && (SessionId.isEmpty() || !Network)) return Error("document-session-unavailable");
        if (viewerSessions_ && LocalOriginal && !Remote && RecoveryPath.isEmpty() && hotExitEnabled()) {
            if (Network) Viewer.networkPath_ = Path;
            Viewer.copyOnly_ = CopyOnly;
            Viewer.id_ = SessionId.isEmpty() ? QUuid::createUuid().toString(QUuid::Id128) : SessionId;
            Viewer.lock_ = viewerRecovery::Acquire(*recovery_, Viewer.id_);
            if (!Viewer.lock_) Viewer.id_.clear();
        }
        if (!SessionId.isEmpty() && !Viewer.lock_) return Error("document-session-unavailable");
        for (const auto& Tab : documents_) if (Tab->hostSlot_ && HostSlot) {
            if (Tab->archivePending_ || Tab->archiveUpdating_) return Error("document-close-dirty");
            // SDK용 교체 대기열에는 복원할 세션의 잠금과 소유권이 없다.
            if (!SessionId.isEmpty() && (!Tab->CloseError().isEmpty() || Tab->loading_ || Tab->navigating_
                || Tab->pane_->IsBusy() || Tab->pane_->IsProcessDocument())) return Error("document-session-busy");
            if(Tab->pane_->IsProcessDocument()&&!Tab->pane_->RequestClose()) {
                pendingHostOpen_={{"path",Path},{"sourceToken",SourceToken},{"broker",Broker},{"displayName",DisplayName},{"readPrefix",ReadPrefix}};
                return {{"replacing",true},{"documentId",Tab->id_}};
            }
            if (Tab->loading_ && RemotePath(Tab->path_)) {
                Tab->cancellation_->request_stop();
                if (Tab->largeTextPrompt_) QMetaObject::invokeMethod(Tab->largeTextPrompt_.data(), &QDialog::reject, Qt::QueuedConnection);
            }
            if (Tab->loading_ || Tab->navigating_ || Tab->saving_ || !Tab->pendingToken_.isEmpty() || Tab->pane_->IsBusy()) {
                pendingHostOpen_ = {{"path", Path}, {"sourceToken", SourceToken}, {"broker", Broker}, {"displayName", DisplayName}, {"readPrefix", ReadPrefix}};
                return {{"replacing", true}, {"documentId", Tab->id_}};
            }
            if (Tab->Dirty()) {
                if (!hosted_ && Tab->pane_->ViewId() == "image" && Tab->session_->ByteSize() > DocumentByteLimit) return Error("document-recovery-budget");
                // SDK owns one slot; a newer pending Load supersedes its predecessor.
                pendingHostOpen_ = {{"path", Path}, {"sourceToken", SourceToken}, {"broker", Broker}, {"displayName", DisplayName}, {"readPrefix", ReadPrefix}};
                Tab->pane_->SetReadOnly(true); Checkpoint(); return {{"replacing", true}, {"documentId", Tab->id_}};
            }
            retire(Tab, true); break;
        }
        for (const auto& Tab : documents_) if (!HostSlot && (Remote || Network || !Tab->viewer_.networkPath_.isEmpty()
            ? QDir::fromNativeSeparators(Tab->path_) == QDir::fromNativeSeparators(Path) :
            !RemotePath(Tab->path_) && !QFileInfo(Path).canonicalFilePath().isEmpty() &&
            QFileInfo(Tab->path_).canonicalFilePath() == QFileInfo(Path).canonicalFilePath()) && Tab->broker_ == Broker && Tab->sourceToken_ == SourceToken) {
            if (!SessionId.isEmpty()) return Error("document-session-duplicate");
            activate(Tab);
            QJsonObject Reply{{"documentId", Tab->id_}, {"duplicate", true}};
            if (Tab->viewer_.lock_) Reply["sessionId"] = Tab->viewer_.id_;
            return Reply;
        }
        if ((!hosted_ && documents_.size() >= 16) || (!tabbed_ && !documents_.empty())) return Error("document-workspace-limit");
        auto Tab = std::make_shared<DocumentWorkspaceWidget::Tab>(); Tab->path_ = Path; Tab->readPrefix_ = std::move(ReadPrefix);
        Tab->viewer_ = std::move(Viewer);
        Tab->videoHandoff_ = Tab->readPrefix_.take("video").toObject();
        Tab->temporary_ = Tab->readPrefix_.take("temporary").toBool();
        Tab->session_->SetUnlimitedBytes(hosted_);
        Tab->hotExitRestore_ = pendingHotExitRestore_;
        Tab->recoveryBaseline_ = pendingRecoveryBaseline_;
        Tab->displayName_ = DisplayName;
        Tab->encodingOverride_ = std::exchange(pendingOpenEncoding_, {});
        Tab->hostSlot_ = HostSlot; Tab->sourceToken_ = SourceToken; Tab->broker_ = Broker; Tab->recovered_ = !RecoveryPath.isEmpty();
        // Dock activation refreshes the Explorer immediately. Mark scratch files before adding the dock.
        if (Untitled != UntitledKind::None) {
            Tab->temporarySource_ = Path;
            nameUntitled(Tab, Untitled == UntitledKind::Image);
        }
        // SDK slots, recovered files and untitled documents have no writable original.
        Tab->originalAuthority_ = !HostSlot && !Broker && SourceToken.isEmpty() && !Tab->recovered_ && Tab->temporarySource_.isEmpty();
        Tab->originalSave_ = Tab->originalAuthority_;
        // 문서 도크: 내용은 문서 칸이다. 닫기 단추는 저장 확인을 거치도록 closeRequested만 보낸다.
        using fm::dock::DockWidget;
        auto* Dock = new DockWidget(QStringLiteral("doc:") + Tab->id_, tr("여는 중…"), this);
        Dock->setDocument(true);
        DockWidget::Features Features = DockWidget::Closable | DockWidget::Focusable | DockWidget::CustomCloseHandling;
        if (tabbed_ && !property("hc.compactPreview").toBool()) Features |= DockWidget::Movable | DockWidget::Floatable;
        else Features |= DockWidget::NoTab;
        Dock->setFeatures(Features);
        Tab->dock_ = Dock;
        if (Remote) Dock->setIcon(fm::style::tabGlyphIcon(Path.startsWith("hc://") ? fm::style::Glyph::Computer : fm::style::Glyph::Server, Dock));
        connect(Dock, &DockWidget::closeRequested, this, [this, Tab] {
            const auto At = std::find(documents_.begin(), documents_.end(), Tab);
            if (At != documents_.end()) { activate(Tab); closeTab(int(std::distance(documents_.begin(), At))); }
        });
        auto* Pane = new DocumentViewPane(Dock);
        Pane->setProperty("hc.quickPreview", property("hc.quickPreview"));
        if (hosted_) {
            // 뷰어 본문과 SQLite의 기본값이 부모 크롬의 글꼴을 물려받지 않게 한다.
            auto Body = QApplication::font();
            Body.setResolveMask(QFont::AllPropertiesResolved);
            Pane->setFont(Body);
        }
        if (property("hc.compactPreview").toBool()) Pane->setProperty("hc.compactPreview", true);
        if (panelBar_) Pane->setProperty("hc.documentTab", true);
        Pane->setProperty("hc.previewPath", Path);
        connect(Pane, &DocumentViewPane::ToolPanelRequested, this, [this, Tab](const QString& Kind) {
            if (Tab->closed_ || active() != Tab || !toolAvailable(Kind)) return;
            for (const auto& Item : Tab->toolPanels_) if (Item.kind_ == Kind && Item.widget_) toolHosts_.value(Kind)->ShowPanel(Item.widget_);
            if (!hosted_ && Kind == QLatin1String("output")) outputToolOpen_ = true;
            showTool(Kind, true, true);
        });
        Pane->SetUnlimitedBytes(hosted_);
        Pane->SetShortcutBindings(shortcutRouter_->Bindings());
        Tab->pane_ = Pane;
        connect(Pane,&DocumentViewPane::SearchRequested,this,[this,Tab](const QString& Query){if(Tab->closed_)return;activate(Tab);openSearch(false);if(searchPanel_)searchPanel_->SetQuery(Query);});
        connect(Pane, &DocumentViewPane::ClipboardRequested, this, [this, Tab](const QString& Mode) { clipboard(Tab, Mode); });
        // Both come from the notice above a text that is shown in part; nothing in it can have been edited.
        connect(Pane, &DocumentViewPane::WholeDocumentRequested, this, [this, Tab] {
            if (Tab->closed_ || Tab->Dirty()) return;
            Tab->largeTextConfirmed_ = true; load(Tab, false);
        }, Qt::QueuedConnection);
        connect(Pane, &DocumentViewPane::LongLineEditingRequested, this, [this, Tab] {
            if (Tab->closed_ || Tab->Dirty()) return;
            Tab->largeTextConfirmed_ = Tab->longLinesConfirmed_ = true; load(Tab, false);
        }, Qt::QueuedConnection);
        connect(Pane,&DocumentViewPane::ContentChanged,this,[this,Tab] {
            if(Tab->loading_||Tab->closed_)return;
            if (Tab->pane_->ViewId() == "text" && Tab->session_->NativeText()) {
                const auto Capture = Tab->pane_->CaptureTextSnapshot();
                const auto Before = Tab->session_->Capabilities();
                const bool WasDirty = Tab->Dirty();
                const auto PreviousError = Tab->error_;
                const auto Result = Tab->session_->ApplyTextSnapshot(Capture);
                Tab->error_ = Result.HasValue() ? QString{} : QString::fromStdString(Result.Failure().code_);
                Tab->session_->SetHistoryState(Tab->pane_->CanUndo(), Tab->pane_->CanRedo());
                verifyTextEquality(Tab);
                const auto After = Tab->session_->Capabilities();
                if (WasDirty != Tab->Dirty() || PreviousError != Tab->error_ || Before.undo_ != After.undo_ || Before.redo_ != After.redo_) update();
                else if (!statusRefresh_->isActive()) statusRefresh_->start();
                if (searchPanel_) searchPanel_->SourcesChanged();
                return;
            }
            auto Serialized=Tab->pane_->SerializeSession();const auto& Bytes=Serialized.bytes_;
            if(Tab->pane_->ViewId()!="text"&&Bytes.isEmpty()){Tab->error_="document-serialization-failed";update();return;}
            auto Result=Tab->session_->Execute("document.setText",Bytes.toStdString());
            if(!Result.HasValue())Tab->error_=QString::fromStdString(Result.Failure().code_);
            else {Tab->error_.clear();Tab->serializationError_=std::move(Serialized.error_);}
            Tab->session_->SetHistoryState(Tab->pane_->CanUndo(),Tab->pane_->CanRedo());update();
            if(searchPanel_)searchPanel_->SourcesChanged();
        });
        connect(Pane,&DocumentViewPane::ViewStateChanged,this,[this,Tab]{
            if (Tab->closed_ || Tab->loading_) return;
            fullStatusRefresh_ = true;
            if (!statusRefresh_->isActive()) statusRefresh_->start();
        });
        connect(Pane,&DocumentViewPane::TextMetricsChanged,this,[this,Tab]{
            if (active() == Tab && !Tab->closed_ && !Tab->loading_ && !statusRefresh_->isActive()) statusRefresh_->start();
        });
        connect(Pane,&DocumentViewPane::EscapeRequested,this,[this,Tab]{if(active()==Tab && !Tab->closed_){if(epubFullscreen_)toggleEpubFullscreen();else if(previewFullscreen_)togglePreviewFullscreen();else escapeViewer();}});
        connect(Pane,&DocumentViewPane::PreviewFullScreenRequested,this,[this,Tab]{if(active()==Tab && !Tab->closed_)togglePreviewFullscreen();});
        connect(Pane,&DocumentViewPane::WorkspaceCommandRequested,this,[this,Tab](const QString& Id){
            if(active()!=Tab || Tab->closed_)return;
            if(Id=="app.settings.rst"||Id=="app.settings.image"){showPreferences();if(preferences_)preferences_->ShowPage(Id.sliced(13));return;}
            if(Id=="app.settings.sqlite"||Id=="app.settings.sqliteKeys"){showPreferences();if(preferences_)preferences_->ShowPage(Id=="app.settings.sqlite"?QStringLiteral("sqlite"):QStringLiteral("sqlite-keys"));return;}
            // 미리보기에 포커스가 있을 때 눌린 창 단축키( 저장 · 새 문서 · 탭 이동 등 ).
            triggerCommand(Id);
        });
        // 변환해서 저장: 문서를 읽거나 저장하는 동안에는 그 진행 줄이 먼저다.
        connect(Pane,&DocumentViewPane::ImageExportProgressed,this,[this,Tab](const DocumentProgress& Progress){
            const auto Kind=Tab->progress_.kind_;
            if(Tab->closed_ || (Kind!=DocumentProgress::Kind::None && Kind!=DocumentProgress::Kind::Export))return;
            Tab->progress_=Progress;refreshProgress(Tab);
        });
        connect(Pane,&DocumentViewPane::ImageExportFinished,this,[this,Tab](const QString& Token,const DocumentProgressResult& Result){
            if(Tab->progress_.token_==Token)Tab->progress_={};
            if(!Tab->closed_ && progressOverlay_ && Tab==active() && progressOverlay_->CurrentToken()==Token)progressOverlay_->Finish(Token,Result);
        });
        connect(Pane,&DocumentViewPane::HostCommandRequested,this,[this,Tab](const QString& Id){runHostCommand(Tab,Id);});
        // 다른 파일을 열고 그 줄로 간다: 이미 열려 있으면 바로, 여는 중이면 다 읽은 뒤에.
        connect(Pane,&DocumentViewPane::OpenAtRequested,this,[this,Tab](const QString& Path,int Line){
            if(Tab->closed_)return;
            const auto Reply=open(Path,false,{},false);
            if(Reply.contains("error")){ShowShellError(Message(Reply["error"].toString()));return;}
            if(auto Target=find(Reply["documentId"].toString())){if(Target->loading_)Target->openLine_=Line;else Target->pane_->GoToLine(Line);}
        });
        // Images (and comic/webtoon books) use the image full screen overlay; EPUB has its own.
        connect(Pane,&DocumentViewPane::FullscreenRequested,this,[this,Tab]{if(active()!=Tab || Tab->closed_)return;if(Tab->pane_->HasBook() && inHostPreview()){requestHostFullscreen(!hostFullscreen_);return;}if(Tab->pane_->ViewId()=="image")findChild<ImageFullscreen*>("imageFullscreen")->Toggle();else toggleEpubFullscreen();});
        connect(Pane,&DocumentViewPane::RetryRequested,this,[this,Tab]{if(!Tab->closed_){activate(Tab);findChild<QAction*>("reloadDocument")->trigger();}});
        connect(Pane,&DocumentViewPane::OpenOtherRequested,this,[this]{if(auto* Open=findChild<QAction*>("openDocument"))Open->trigger();});
        connect(Pane,&DocumentViewPane::ReadingVolumeChanged,this,[this,Tab](const QString& Path){
            if(Tab->closed_ || Tab->loading_)return;
            Tab->path_=Path;Tab->input_.path_=Path;Tab->readingPath_=Path;Tab->readingEntry_.clear();
            Tab->displayName_.clear();Tab->recoveredName_.clear();Tab->sourceToken_.clear();
            Tab->archiveNavigationToken_.clear();
            Tab->originalAuthority_=false;Tab->originalSave_=false;Tab->broker_=false;Tab->hostSlot_=false;
            const auto Started=Tab->session_->BeginOpen(true);
            if(Started.HasValue()){
                SourceIdentity Source{{},{},Path.toUtf8().toStdString(),{},false};
                Tab->session_->CompleteOpen(Started.Value(),OpenedDocument{std::move(Source),{}});
                recordRecent(Tab);
            }
            update();
        });
        connect(Pane,&DocumentViewPane::ReadingSelected,this,[this,Tab]{Tab->originalSave_=false;Tab->broker_=false;});
        connect(Pane, &DocumentViewPane::ArchiveImageStepRequested, this, [this, Tab](int Direction) { navigateImage(Tab, Direction); });
        connect(Pane,&DocumentViewPane::OpenRequested,this,[this,Tab](const QString& Path) {
            if(Tab->closed_)return;
            if(Tab->pane_->CanEditEpub() && QFileInfo(Path).canonicalFilePath()==QFileInfo(Tab->path_).canonicalFilePath()) {
                activate(Tab);findChild<QAction*>("reloadDocument")->trigger();return;
            }
            if(Tab->pane_->ViewId()=="image")navigateImage(Tab,Path);
            else open(Path,false,{},false);
        });
        connect(Pane,&DocumentViewPane::SaveRequested,this,[this,Tab] {
            activate(Tab);
            findChild<QAction*>(Tab->remote_ && Tab->originalSave_ ? "saveDocument" : "saveDocumentAs")->trigger();
        });
        connect(Pane,&DocumentViewPane::EpubSaveRequested,this,[this,Tab](bool SaveAs) {if(Tab->closed_)return;activate(Tab);findChild<QAction*>(SaveAs?"saveDocumentAs":"saveDocument")->trigger();});
        connect(Pane,&DocumentViewPane::EditEpubRequested,this,[this,Tab]{const auto Result=editEpub(Tab);if(Result.contains("error")){Tab->error_=Result["error"].toString();update();}});
        connect(Pane,&DocumentViewPane::EditImageRequested,this,[this](const QImage& Image){
            const auto Path=recoveryRoot_+"/image-copy-"+QUuid::createUuid().toString(QUuid::Id128)+".png";
            QByteArray Bytes;QBuffer Buffer(&Bytes);Buffer.open(QIODevice::WriteOnly);QDir().mkpath(recoveryRoot_);
            if(!Image.save(&Buffer,"PNG")||!StoreCopy(Path,Bytes)){ShowShellError(tr("이미지 사본을 만들지 못했습니다."));return;}
            open(Path, false, {}, false, {}, {}, {}, UntitledKind::Image);
        });
        connect(Pane,&DocumentViewPane::EncodingRequested,this,[this,Tab](const QString&) {Tab->error_="document-encoding-unrepresentable";update();});
        connect(Pane,&DocumentViewPane::ReinterpretRequested,this,[this,Tab](const QString& Encoding) {
            // Re-decodes the file on disk; edits are not carried over (the menu heading says so).
            if(Tab->closed_ || Tab->loading_ || Tab->temporarySource_.size())return;
            if(Tab->Dirty() && hc::ui::MessageDialog::question(this,tr("다른 인코딩으로 다시 읽기"),
                tr("편집 내용을 폐기하고 %1(으)로 다시 읽으시겠습니까?").arg(EncodingInfo(Encoding).label_),QMessageBox::Discard|QMessageBox::Cancel)!=QMessageBox::Discard)return;
            Tab->encodingOverride_=CanonicalEncodingName(Encoding);load(Tab,true);
        });
        connect(Pane,&DocumentViewPane::StatusPickerRequested,this,[this,Tab](const QString& Id){if(active()==Tab)openStatusPicker(Id);});
        documents_.push_back(Tab); workspace_.Add(Tab->session_);
        Dock->setWidget(Pane, DockWidget::InsertMode::ForceNoScrollArea);
        docks_->addDockWidgetToCentral(Dock);
        activate(Tab);
        if (SessionId.isEmpty()) load(Tab, false, RecoveryPath);
        else restoreViewerSession(Tab);
        QJsonObject Reply{{"documentId", Tab->id_}, {"loading", true}};
        if (Tab->viewer_.lock_) Reply["sessionId"] = Tab->viewer_.id_;
        return Reply;
    }
    void DocumentWorkspaceWidget::navigateImage(const std::shared_ptr<Tab>& Tab, ImageNavigation Target)
    {
        if(Tab->closed_||Tab->loading_||Tab->navigating_||Tab->choosingSavePath_||Tab->saving_||Tab->checkpointing_||!Tab->pendingToken_.isEmpty()
            ||Tab->pane_->IsEditing()||Tab->pane_->ViewId()!="image"||Tab->archivePending_)return;
        const auto* Direction = std::get_if<int>(&Target);
        if (Direction ? Tab->archiveNavigationToken_.isEmpty() : !QFileInfo(std::get<QString>(Target)).isAbsolute()) return;
        if(Tab->Dirty()){
            const auto Choice=closePrompt_?closePrompt_(Tab->id_):int(hc::ui::MessageDialog::question(this,tr("변경 내용 저장"),
                tr("다음 이미지를 열기 전에 변경 내용을 저장하시겠습니까?"),QMessageBox::Save|QMessageBox::Discard|QMessageBox::Cancel));
            if(Choice==QMessageBox::Save){
                Tab->navigationAfterSave_=Target;activate(Tab);findChild<QAction*>("saveDocument")->trigger();
                if(!Tab->choosingSavePath_&&!Tab->saving_&&Tab->pendingToken_.isEmpty())Tab->navigationAfterSave_.reset();
                return;
            }
            if(Choice!=QMessageBox::Discard)return;
        }
        if (Direction) {
            Tab->archiveImageStep_ = {{"request", QUuid::createUuid().toString(QUuid::Id128)}, {"direction", *Direction}};
            Tab->navigating_ = true;
            Tab->pane_->setEnabled(false);
            Tab->error_.clear();
            update();
        } else loadAdjacentImage(Tab, std::get<QString>(Target));
    }
    void DocumentWorkspaceWidget::loadAdjacentImage(const std::shared_ptr<Tab>& Tab, const QString& Path,
        QString SourceToken, QString DisplayName, QString ReadingEntry)
    {
        // Decode before replacing source identity, so a failed transition keeps the old image and edits.
        const auto Revision=Tab->Revision();
        Tab->navigating_=true;Tab->pane_->setEnabled(false);Tab->error_.clear();
        Tab->navigationSourceToken_ = SourceToken;
        Tab->cancellation_=std::make_shared<std::stop_source>();const auto Cancellation=Tab->cancellation_;
        auto* Watcher=new QFutureWatcher<storage::Result<TextInput>>(this);
        // Only the overlay follows a slow read. Keep the old document and its undo history
        // authoritative until the new file has passed all revision and format checks.
        struct PendingFrame { std::mutex mutex_; QImage image_; };
        const auto Frame = std::make_shared<PendingFrame>();
        auto* PreviewTimer = new QTimer(Watcher);
        connect(PreviewTimer, &QTimer::timeout, this, [Tab, Cancellation, Frame, Revision] {
            if (Tab->closed_ || !Tab->navigating_ || Tab->cancellation_ != Cancellation
                || Cancellation->stop_requested() || Tab->Revision() != Revision) return;
            QImage Image;
            { std::lock_guard Lock(Frame->mutex_); Image = std::exchange(Frame->image_, {}); }
            if (!Image.isNull()) Tab->pane_->ShowLoadingPreview(Image);
        });
        PreviewTimer->start(16);
        connect(Watcher,&QFutureWatcherBase::finished,this,[this,Tab,Watcher,Revision,PreviewTimer,Cancellation,DisplayName=std::move(DisplayName),ReadingEntry=std::move(ReadingEntry)]{
            PreviewTimer->stop();
            auto Result=Watcher->result();DeleteCompletedImageWork(Watcher);
            if(Tab->closed_ || Tab->cancellation_ != Cancellation)return;
            Tab->pane_->ShowLoadingPreview({});
            Tab->navigating_=false;Tab->pane_->setEnabled(true);
            const auto Token = std::exchange(Tab->navigationSourceToken_, {});
            const bool Archive = !Token.isEmpty();
            if (Cancellation->stop_requested()) {
                Tab->error_.clear();
            }else if(!Result.HasValue() || Result.Value().viewId_ != "image"
                || (Tab->input_.book_ ? !Archive || !Result.Value().book_ : Result.Value().image_.isNull() || Result.Value().book_)){
                Tab->error_=Result.HasValue()?"document-image-navigation-format":QString::fromStdString(Result.Failure().code_);
            }else if(Tab->Revision()!=Revision||Tab->saving_||!Tab->pendingToken_.isEmpty()){
                Tab->error_="document-image-navigation-changed";
            }else{
                auto Started=Tab->session_->BeginOpen(true);
                if(!Started.HasValue())Tab->error_=QString::fromStdString(Started.Failure().code_);
                else{
                    const auto Temporary=Tab->temporarySource_;
                    Tab->pane_->Cancel();
                    Tab->input_=std::move(Result.Value());Tab->path_=Tab->input_.path_;
                    Tab->sourceToken_=Token;Tab->archiveNavigationToken_=Token;Tab->broker_=false;Tab->hostSlot_=false;
                    Tab->originalAuthority_ = !Archive;Tab->temporary_ = Archive;
                    Tab->originalSave_ = !Archive && !Tab->input_.partialImage_ && !(Tab->input_.source_.attributes_ & 1u) && !IsCompositeOnlyImage(Tab->input_.bytes_);
                    if (!Archive) Tab->readingPath_.clear();
                    Tab->readingEntry_ = Tab->input_.book_ ? QString{} : ReadingEntry;
                    Tab->displayName_ = DisplayName;
                    Tab->recoveredName_.clear();
                    Tab->pane_->setProperty("hc.previewPath", Tab->path_);
                    Tab->temporarySource_.clear();Tab->recovered_=false;Tab->closeAfterSave_=false;
                    Tab->checkpointedRevision_=(std::numeric_limits<std::uint64_t>::max)();
                    Tab->loading_=true;Tab->pane_->SetReadingSource(Tab->readingPath_, Tab->readingEntry_, Archive);
                    Tab->pane_->Load(Tab->input_,!Archive,!hosted_);Tab->loading_=false;
                    SourceIdentity Source{Tab->input_.source_,{},Tab->path_.toUtf8().toStdString(),Token.toStdString(),Tab->originalSave_};
                    Tab->session_->SetBinaryContent(true);
                    {auto Serialized=Tab->pane_->SerializeSession();Tab->serializationError_=Serialized.error_;Tab->session_->CompleteOpen(Started.Value(),OpenedDocument{std::move(Source),Serialized.bytes_.toStdString()});}
                    if (Tab->pane_->ViewId()=="text") Tab->session_->AdoptTextSnapshot(Tab->pane_->CaptureTextSnapshot());
                    Tab->pane_->SetClipboardBroker(clipboardBroker_);
                    if(auto* Input=Tab->pane_->InputWidget()){Input->installEventFilter(this);for(auto* Child:Input->findChildren<QWidget*>())Child->installEventFilter(this);}
                    cleanupRecovery(Tab,Revision);
                    if(!Temporary.isEmpty()&&Temporary!=Tab->path_)QFile::remove(Temporary);
                }
            }
            if(active()==Tab){setFocusProxy(Tab->pane_->InputWidget());Tab->pane_->Focus();}
            update();tryFinishClose();
        });
        const QSize Bounds=(Tab->pane_->size()*Tab->pane_->devicePixelRatioF()).expandedTo(QSize(256,256));
        Watcher->setFuture(QtConcurrent::run([Path,Cancellation,Bounds,Frame,Viewer=hosted_]{
            storage::OperationContext Context;Context.stopToken_=Cancellation->get_token();
            Context.progressClock_=std::make_shared<storage::ProgressClock>(std::chrono::seconds(30));
            return ReadDocumentFile(Path,Context,Viewer,[Frame](QImage Image) {
                std::lock_guard Lock(Frame->mutex_);
                Frame->image_ = std::move(Image);
            },Bounds,{},{},true);
        }));
        update();
    }
    // Windows의 공유 경로 열기는 취소 요청 뒤에도 오래 걸릴 수 있다. 읽기 작업은 창이나 사본을 참조하지 않는다.
    static storage::Result<TextInput> readNetworkOriginal(const QString& Path, const QString& Encoding,
        LargeTextOptions Large, std::stop_token Stop)
    {
        std::stop_source Cancel;
        const auto End = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        auto Read = QtConcurrent::run([Path, Encoding, Large, End, Token = Cancel.get_token()] {
            storage::OperationContext Context;
            Context.stopToken_ = Token;
            Context.deadline_ = End;
            if (auto Failure = Context.Check({"document"})) return storage::Result<TextInput>{*Failure};
            return ReadDocumentFile(Path, Context, true, {}, {}, {}, {}, false, Encoding, Large);
        });
        while (!Read.isFinished()) {
            if (Stop.stop_requested() || std::chrono::steady_clock::now() >= End) {
                Cancel.request_stop();
                return viewerRecovery::Failure("document-network-original-unavailable");
            }
            QThread::msleep(10);
        }
        return Read.takeResult();
    }

    void DocumentWorkspaceWidget::load(const std::shared_ptr<Tab>& Tab, bool Discard, const QString& RecoveryPath)
    {
        if (Tab->choosingSavePath_ || Tab->saving_ || Tab->navigating_ || !Tab->pendingToken_.isEmpty()) return;
        if(Discard)Tab->pane_->DiscardEpubRecovery();
        if(Tab->pane_->IsProcessDocument()&&!Tab->pane_->RequestClose()) {Tab->reloadAfterClose_=true;return;}
        Tab->reloadAfterClose_=false;
        auto Started = Tab->session_->BeginOpen(Discard); if (!Started.HasValue()) { Tab->error_ = QString::fromStdString(Started.Failure().code_); update(); return; }
        Tab->cancellation_->request_stop(); Tab->cancellation_ = std::make_shared<std::stop_source>();
        Tab->loading_ = true; Tab->pane_->SetReadOnly(true);Tab->pane_->ShowLoadingPreview({});Tab->pane_->HideOpenError(); Tab->error_.clear();
        Tab->loadingImage_ = {};
        const auto Generation = Started.Value(); auto Cancellation = Tab->cancellation_; const auto Path = Tab->path_;
        if (RemotePath(Path) && RecoveryPath.isEmpty()) {
            if (Tab->everReady_ && Tab->readPrefix_.contains("remoteId")) Tab->readPrefix_["reload"] = true;
            Tab->remote_ = RemoteDocument::Start(this, Path, Tab->readPrefix_, Cancellation->get_token());
            Tab->remote_->videoSettings_ = appliedPreferences_["video"].toObject();
            Tab->displayName_ = QDir::fromNativeSeparators(Tab->remote_->display_).section('/', -1);
        }
        // After a replaced document has gone: its renderer serves this one.
        QTimer::singleShot(0,this,[Tab,Path,Editor=!hosted_]{if(Tab->loading_&&!Tab->closed_)MarkdownDocumentView::Prepare(Path,Editor);});
        // A hosted viewer's first open is shown by the HyperCommander surface; only later reads use the overlay.
        if (!hosted_ || Tab->everReady_ || Tab->remote_) {
            const auto Name = QFileInfo(Path).fileName();
            const bool Reinterpret = !Tab->encodingOverride_.isEmpty() && Tab->input_.viewId_ == "text" && Tab->everReady_;
            Tab->progress_ = {Reinterpret ? DocumentProgress::Kind::Reinterpret : DocumentProgress::Kind::Read, Tab->id_ + ":read:" + QString::number(Generation),
                Reinterpret ? tr("다시 읽는 중 · %1 (%2)").arg(Name, EncodingInfo(Tab->encodingOverride_).label_) : tr("여는 중 · %1").arg(Name), std::nullopt, std::nullopt, true};
        } else Tab->progress_ = {};
        refreshProgress(Tab);
        auto* Watcher = new QFutureWatcher<storage::Result<TextInput>>(this);
        struct PreviewState {
            bool networkChanged_ = false;
            std::mutex mutex_;
            std::atomic_bool published_{false};
            QImage image_;
            QString text_;
            QJsonObject preparation_;
            qint64 lastShown_ = 0;
        };
        Tab->preparation_={};
        const auto Progress=std::make_shared<PreviewState>();
        auto* PreviewTimer=new QTimer(Watcher);PreviewTimer->setInterval(50);
        const auto PublishPreview=[this,Tab,Generation,Cancellation,Progress]() {
            if(Tab->closed_ || !Tab->loading_ || Cancellation->stop_requested() || Generation!=Tab->session_->Snapshot().generation_)return;
            QImage Image;QString Text;{std::lock_guard Lock(Progress->mutex_);Image=Progress->image_;Text=Progress->text_;Tab->preparation_=Progress->preparation_;}
            if (!Image.isNull() && Progress->lastShown_!=Image.cacheKey()) {
                Progress->lastShown_=Image.cacheKey();
                Tab->pane_->ShowLoadingPreview(Image);
                if (hosted_ && Tab->loadingImage_.isEmpty()) Tab->loadingImage_ = EncodeLoadingImageFrame(Image);
            }
            else if(!Text.isEmpty())Tab->pane_->ShowTextLoadingPreview(Text);
            if(Tab->progress_.kind_==DocumentProgress::Kind::Read) {
                const auto Name=documentName(*Tab);const auto& State=Tab->preparation_;
                const auto Done=State["bytesDone"].toInteger(),Total=State["bytesTotal"].toInteger();
                const auto Items=State["itemsDone"].toInteger(),ItemsTotal=State["itemsTotal"].toInteger();
                if (Tab->remote_ && Total > 0) {
                    Tab->progress_.label_ = tr("내려받는 중 · %1 · %2").arg(Name, QLocale().formattedDataSize(Total));
                    Tab->progress_.fraction_ = double(Done) / double(Total);
                }
                else if(ItemsTotal>0){Tab->progress_.label_=tr("이미지 분석 중 · %1").arg(Name);Tab->progress_.fraction_=double(qMin(Items,ItemsTotal))/double(ItemsTotal);Tab->progress_.count_.reset();}
                else if(Items>0){Tab->progress_.label_=tr("목록 확인 중 · %1 · %2개").arg(Name).arg(Items);Tab->progress_.fraction_.reset();Tab->progress_.count_=Items;}
                else if(Total>0 && Done<Total){Tab->progress_.label_=tr("읽는 중 · %1").arg(Name);Tab->progress_.fraction_=double(Done)/double(Total);}
                else {Tab->progress_.label_=tr("여는 중 · %1").arg(Name);Tab->progress_.fraction_.reset();}
                refreshProgress(Tab);
            }
        };
        connect(PreviewTimer,&QTimer::timeout,this,PublishPreview);
        PreviewTimer->start();
        // QPromise can outlive a closing tab. Its watcher delivers the first
        // image or text on the GUI event loop; later publications remain coalesced.
        auto FirstPreview=std::make_shared<QPromise<void>>();
        auto* FirstWatcher=new QFutureWatcher<void>(Watcher);
        connect(FirstWatcher,&QFutureWatcherBase::finished,PreviewTimer,PublishPreview);
        FirstPreview->start();
        FirstWatcher->setFuture(FirstPreview->future());
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Tab, Watcher, PreviewTimer, Progress, Generation, Discard] {
            PreviewTimer->stop(); Tab->preparation_={};
            auto Result = Watcher->result();
            if(Result.HasValue()&&Result.Value().viewId_=="image")DeleteCompletedImageWork(Watcher);else Watcher->deleteLater();
            if (Tab->closed_ || Generation != Tab->session_->Snapshot().generation_) return;
            Tab->loading_ = false;
            Tab->loadingImage_ = {};
            if (!Result.HasValue() && (Result.Failure().code_ == "document-large-text-confirmation" ||
                Result.Failure().code_ == "remote-download-confirmation")) {
                const bool Download = Result.Failure().code_ == "remote-download-confirmation";
                const auto Size = QString::fromStdString(Result.Failure().userAction_).toLongLong();
                QDialog* Prompt = nullptr;
                if (Download) {
                    Prompt = remote::peer::ui::Original(Tab->pane_, Tab->remote_->name_, Tab->remote_->display_,
                        std::optional<quint64>(Size), Tab->remote_->largeOnly_, [](bool LargeOnly) {
                            AppSettings Preferences;
                            Preferences.setValue("common/askLargeOriginalOnly", LargeOnly);
                        });
                    // 공용 창은 최상위 창에 붙는다. 문서를 닫으면 질문도 함께 사라져야 한다.
                    Prompt->setParent(Tab->pane_, Prompt->windowFlags());
                } else {
                    auto* Box = new hc::ui::MessageDialog(QMessageBox::Warning, tr("대용량 텍스트 열기"),
                        tr("%1은(는) %2입니다. 전체 문서를 열겠습니까?").arg(documentName(*Tab), QLocale().formattedDataSize(Size, 2)),
                        QMessageBox::Open | QMessageBox::Cancel, Tab->pane_);
                    Box->setTextFormat(Qt::PlainText);
                    Box->setDefaultButton(QMessageBox::Cancel);
                    Prompt = Box;
                }
                Prompt->setObjectName("largeTextOpenConfirmation");
                Prompt->setAttribute(Qt::WA_DeleteOnClose);
                Tab->loading_ = true;
                Tab->largeTextPrompt_ = Prompt;
                connect(Prompt, &QDialog::finished, this, [this, Tab, Generation, Discard](int Choice) {
                    Tab->largeTextPrompt_.clear();
                    if (Tab->closed_ || Generation != Tab->session_->Snapshot().generation_) return;
                    Tab->loading_ = false;
                    finishProgress(Tab, false);
                    if ((Choice == QMessageBox::Open || Choice == QDialog::Accepted)
                        && !Tab->cancellation_->stop_requested() && !Tab->closeRequested_) {
                        Tab->largeTextConfirmed_ = true;
                        load(Tab, Discard);
                    } else if (Tab->everReady_) {
                        Tab->session_->ResumeAfterCancelledOpen(Generation);
                        Tab->pane_->SetReadOnly(false);
                        Tab->pane_->ShowLoadingPreview({});
                        update();
                        tryFinishClose();
                    } else {
                        Tab->session_->CompleteOpen(Generation, storage::Error{storage::ErrorCategory::Cancelled, "cancelled"});
                        if (Tab->hostSlot_ && !pendingHostOpen_.isEmpty()) Checkpoint();
                        else retire(Tab, true);
                        update();
                        tryFinishClose();
                    }
                });
                Prompt->open();
                return;
            }
            if(!Result.HasValue())finishProgress(Tab,false,Result.Failure().category_==storage::ErrorCategory::Cancelled?QString():QString::fromStdString(Result.Failure().code_));
            if (!Result.HasValue()) {
                Tab->pane_->ShowLoadingPreview({});
                if(Result.Failure().category_!=storage::ErrorCategory::Cancelled){
                    QImage Image;QString Text;{std::lock_guard Lock(Progress->mutex_);Image=Progress->image_;Text=Progress->text_;Tab->preparation_=Progress->preparation_;}
                    Tab->pane_->ShowLoadingPreview(Image,true);
                    // 부분 그림이 없으면 빈 문서 자리 대신 오류 화면(무엇이 · 왜 · 영향 · 다음 행동 · 접힌 세부 정보).
                    if (Image.isNull()) {
                        const auto Code = QString::fromStdString(Result.Failure().code_);
                        auto Screen = hc::ui::DescribeDocumentScreen(Code, Tab->path_, Result.Failure());
                        if (Code == "document-video-limit") {
                            Screen.description_ = Message(Code);
                            Screen.hint_ = tr("로컬에 복사해 열거나 동영상 설정에서 임시 파일 크기 제한을 조정하세요.");
                        }
                        Tab->pane_->ShowOpenError(Screen);
                    }
                }
                if (Tab->hotExitRestore_) restorationIncomplete_ = true;
                Tab->session_->CompleteOpen(Generation, Result.Failure()); Tab->error_ = QString::fromStdString(Result.Failure().code_);
            }
            else {
                Tab->input_ = std::move(Result.Value()); if (!Tab->remote_) Tab->path_ = Tab->input_.path_;
                if (!Tab->temporarySource_.isEmpty() && !Tab->originalAuthority_ && Tab->input_.viewId_ == "text") {
                    AppSettings Settings;
                    const auto Encoding = Settings.value("textView/saveEncoding").toString();
                    Tab->input_.encoding_ = CanonicalEncodingName(Encoding).isEmpty() ? QStringLiteral("UTF-8") : CanonicalEncodingName(Encoding);
                    const int Bom = Settings.value("textView/saveBomMode").toInt();
                    Tab->input_.bom_ = EncodingInfo(Tab->input_.encoding_).bomCapable_ && (Bom == 1 || (Bom == 0 && Tab->input_.encoding_.startsWith("UTF-16")));
                    Tab->input_.textSnapshot_.reset();
                }
                if (Tab->input_.recoveryRecord_) {
                    const auto &Record = *Tab->input_.recoveryRecord_;
                    const auto Origin = QString::fromStdString(Record.document_.source_.localPath_);
                    if (!hosted_ && Record.text_ && !Record.text_->untitled_ && Record.document_.source_.sourceToken_.empty()
                        && RemotePath(Origin) && Record.text_->baselineSha256_.size() == 64) {
                        auto Hash = QByteArray::fromHex(QByteArray::fromStdString(Record.text_->baselineSha256_));
                        if (Hash.size() == 32) {
                            Tab->remote_ = RemoteDocument::Start(this, Origin, {}, {}, true);
                            Tab->path_ = Tab->input_.path_ = Origin;
                            Tab->displayName_ = QDir::fromNativeSeparators(Tab->remote_->display_).section('/', -1);
                            Tab->input_.source_ = {};
                            Tab->input_.source_.locator_ = *remote::Parse(Origin);
                            Tab->input_.hash_ = Hash;
                        }
                    }
                    Tab->originalAuthority_ = Tab->remote_ || Tab->input_.recoveryOriginalMatched_;
                    Tab->recovered_ = !Tab->originalAuthority_;
                    if (!Tab->originalAuthority_) {
                        Tab->temporarySource_ = Tab->path_;
                        if (Tab->viewer_.lock_) Tab->broker_ = false;
                    }
                }
                if (Tab->input_.recoveryOrigin_) Tab->recoveredName_ = tr("복구 · ") + QFileInfo(QString::fromStdString(Tab->input_.recoveryOrigin_->localPath_)).fileName();
                const bool Hwp=hc::document::IsWebDocumentFormat(Tab->input_.viewId_);
                // SQLite 는 sqlite3 가 파일을 직접 쓴다(커밋). 문서 바이트 저장 · 중개 저장을 쓰지 않는다.
                const bool Sqlite=Tab->input_.viewId_=="sqlite";
                const bool Video = Tab->input_.viewId_ == "video";
                if (Video) {
                    Tab->input_.video_ = {{"config", settingsPath_}, {"name", Tab->displayName_},
                        {"settings", appliedPreferences_["video"]}, {"shortcuts", appliedPreferences_["shortcuts"]},
                        {"handoff", std::exchange(Tab->videoHandoff_, {})}, {"preview", property("hc.quickPreview").toBool()},
                        {"child", property("hc.videoChild").toBool()}, {"temporary", Tab->temporary_ || bool(Tab->remote_)}};
                }
                const bool CompositeOnly = Tab->input_.sheet_ || Tab->input_.partialImage_ || (Tab->input_.viewId_ == "image" && IsCompositeOnlyImage(Tab->input_.bytes_));
                // Shown in part: there is no complete text to write back.
                const bool PartialText = Tab->input_.prefixTotal_ >= 0 || Tab->input_.parts_;
                Tab->originalSave_ = !Hwp && !Sqlite && !Video && !CompositeOnly && !PartialText && Tab->originalAuthority_ && !Tab->input_.book_ && !Tab->recovered_ && !(Tab->input_.source_.attributes_ & 1u);
                if (Tab->viewer_.lock_ && !Tab->sourceToken_.isEmpty()) Tab->originalSave_ = false;
                if(Hwp || Sqlite || Video || Tab->input_.viewId_=="epub")Tab->broker_=false;
                if (Tab->input_.book_ || CompositeOnly || PartialText) Tab->broker_ = false;
                SourceIdentity Source{Tab->input_.source_, {}, Tab->path_.toUtf8().toStdString(), Tab->sourceToken_.toStdString(),
                    (Tab->originalSave_ || Tab->broker_) && !Tab->recovered_};
                Tab->loading_=true;
                Tab->pane_->SetReadingSource(Tab->readingPath_,Tab->readingEntry_,!Tab->archiveNavigationToken_.isEmpty());
                Tab->pane_->ConfigureHwp(hwpRuntime_);
                if (Tab->input_.viewId_ == "epub") Tab->pane_->ConfigureEpub(epubRuntime_ ? *epubRuntime_ : MakeProductEpubRuntime(QCoreApplication::applicationDirPath()),!hosted_);
                const auto SqliteKey = std::exchange(Tab->newSqliteKey_, {});
                const auto RecoveredText = std::exchange(Tab->input_.recovered_, {});
                const bool Loaded=Tab->pane_->Load(Tab->input_,Tab->originalAuthority_,!hosted_||(!Tab->temporarySource_.isEmpty() && !MarkdownDocumentView::IsHtmlPath(Tab->input_.path_)),&SqliteKey);
                if (auto* Player = Tab->pane_->Video()) {
                    connect(Player, &VideoDocument::SettingsError, this, [this](const QString& Message) { ShowShellError(Message); });
                    connect(Player, &VideoDocument::SourceReopened, this, [this, Tab, Player] {
                        if (Tab->closed_ || Tab->pane_->Video() != Player || Tab->error_ != "document-external-missing") return;
                        Tab->error_.clear();
                        update();
                    });
                    connect(Player, &VideoDocument::Cancelled, this, [this, Tab] {
                        const auto At = std::find(documents_.begin(), documents_.end(), Tab);
                        if (At != documents_.end()) closeTab(int(std::distance(documents_.begin(), At)));
                    }, Qt::QueuedConnection);
                    connect(Player, &VideoDocument::Returned, this, [this, Tab] {
                        if (Tab->closed_) return;
                        activate(Tab);
                        if (isMinimized()) showNormal();
                        raise();
                        activateWindow();
                    });
                    connect(Player, &VideoDocument::Navigated, this, [this, Tab](const QString& Path) {
                        Tab->path_ = Tab->input_.path_ = Path;
                        Tab->displayName_ = QFileInfo(Path).fileName();
                        Tab->error_.clear();
                        recordRecent(Tab);
                        update();
                    });
                }
                Tab->input_.utf8_.clear();
                Tab->input_.textSnapshot_.reset();
                Tab->input_.loaded_.reset();
                Tab->loading_=false;
                if(!Loaded){Tab->session_->CompleteOpen(Generation,storage::Error{storage::ErrorCategory::InvalidRequest,"document-view-load"});Tab->error_="document-view-load";finishProgress(Tab,false,Tab->error_);Tab->pane_->ShowOpenError(hc::ui::DescribeDocumentScreen(Tab->error_,Tab->path_));}
                else {
                    Tab->everReady_=true;finishProgress(Tab,true);
                    Tab->session_->SetBinaryContent(true);
                    const bool NativeTextView = Tab->pane_->ViewId() == "text";
                Tab->session_->SetUnlimitedBytes(hosted_ || NativeTextView || Tab->pane_->ViewId() == "pdf");
                Tab->pane_->SetUnlimitedBytes(hosted_ || NativeTextView);
                    // D10: a preserved PDF opens dirty, against its original's bytes (reattached) or, as a copy, against nothing.
                    const bool PdfRecovery = Tab->input_.recoveryRecord_ && !Tab->input_.recoveryRecord_->text_;
                    {
                        const bool NativeText = Tab->pane_->ViewId() == "text";
                        auto Serialized = NativeText ? DocumentViewPane::SessionSerialization{} : Tab->pane_->SerializeSession();
                        Tab->serializationError_ = Serialized.error_;
                        auto Baseline = !PdfRecovery ? Serialized.bytes_.toStdString()
                            : Tab->input_.recoveryOriginalMatched_ ? Tab->input_.recoveryRecord_->bytes_ : std::string{};
                        Tab->session_->CompleteOpen(Generation, OpenedDocument{std::move(Source), std::move(Baseline)});
                        if (NativeText) Tab->session_->AdoptTextSnapshot(Tab->pane_->CaptureTextSnapshot());
                        resetRecoveryText(Tab);
                        if (PdfRecovery) {
                            Tab->session_->Execute("document.setText", Serialized.bytes_.toStdString());
                            Tab->session_->MarkRecovered();
                            if (Tab->hotExitRestore_ && !hosted_) { auto Origin = *Tab->input_.recoveryRecord_; Origin.bytes_.clear(); restoredOriginals_.push_back(std::move(Origin)); }
                            Tab->input_.recoveryRecord_->bytes_.clear();
                            Tab->recoveryNotice_ = Tab->originalAuthority_ ? tr("저장하지 않은 주석을 복구했습니다. 원본 파일은 변경하지 않았습니다.")
                                : tr("복구 내용을 별도 문서로 열었습니다. 원본 파일은 변경하지 않았습니다.");
                        }
                    }
                    if (Tab->input_.recoveryRecord_ && !PdfRecovery) {
                        const auto Record = *Tab->input_.recoveryRecord_;
                        Tab->loading_ = true;
                        const bool Restored = Tab->pane_->RestoreTextRecovery(Record, RecoveredText, Tab->input_.recoveredUtf16Count_);
                        Tab->loading_ = false;
                        if (Restored) {
                            if (Tab->session_->NativeText()) {
                                const auto Text = Tab->pane_->CaptureTextSnapshot(); const auto Unencodable = Text.SerializationError();
                                Tab->serializationError_ = Unencodable.empty() ? std::nullopt : std::optional(storage::Error{storage::ErrorCategory::InvalidRequest, Unencodable});
                                Tab->session_->ApplyTextSnapshot(Text);
                            } else {
                                auto Serialized = Tab->pane_->SerializeSession(); Tab->serializationError_ = Serialized.error_;
                                Tab->session_->Execute("document.setText", Serialized.bytes_.toStdString());
                            }
                            Tab->session_->MarkRecovered();
                            if (Tab->hotExitRestore_ && !hosted_) { auto Origin = Record; Origin.bytes_.clear(); Origin.native_.reset(); restoredOriginals_.push_back(std::move(Origin)); }
                            Tab->input_.recoveryRecord_->bytes_.clear(); Tab->input_.recoveryRecord_->native_.reset();
                            // D8: an untitled document keeps its number (and .md, from the restored copy's extension).
                            if (Record.text_->untitled_) nameUntitled(Tab, false, int(Record.text_->untitledNumber_));
                            else if (Tab->originalAuthority_) Tab->recoveredName_.clear();
                            Tab->recoveryNotice_ = Tab->originalAuthority_ ? tr("저장하지 않은 변경을 복구했습니다. 원본 파일은 변경하지 않았습니다.")
                                : tr("복구 내용을 별도 문서로 열었습니다. 원본 파일은 변경하지 않았습니다.");
                            if (Record.olderGeneration_) Tab->recoveryNotice_ += "\n" + tr("마지막 복구 사본이 손상되어 그 전 사본으로 복구했습니다. 마지막 편집 일부가 빠졌을 수 있습니다.");
                        } else {
                            // The editor is empty or incomplete here. Nothing of it may reach the original.
                            Tab->error_ = "document-recovery-text-restore"; Tab->originalSave_ = Tab->broker_ = false;
                            Tab->pane_->LockText();
                            if (Tab->hotExitRestore_) restorationIncomplete_ = true;
                        }
                    }
                    if (Tab->viewer_.lock_ && Tab->hotExitRestore_ && Tab->recovered_) {
                        auto& Session = Tab->viewer_;
                        if (Session.networkPath_.isEmpty()) {
                            Tab->recoveryNotice_.prepend(tr("원본 파일이 바뀌었거나 원본을 확인할 수 없습니다.") + "\n");
                        } else {
                            Session.detached_ = true;
                            Session.comparison_ = Progress->networkChanged_ ? "changed" : "unavailable";
                            const auto& Record = *Tab->input_.recoveryRecord_;
                            Session.baseline_ = QByteArray::fromHex(Record.text_
                                ? QByteArray::fromStdString(Record.text_->baselineSha256_) : Tab->recoveryBaseline_.toLatin1());
                            Tab->recoveryNotice_ = (Progress->networkChanged_ ? tr("네트워크 원본이 바뀌어 별도 사본으로 열었습니다.")
                                : tr("네트워크 원본을 확인할 수 없어 이 PC에 보관한 사본을 열었습니다."))
                                + "\n" + Session.networkPath_ + "\n" + tr("이 항목을 누르면 원본을 다시 비교합니다.");
                        }
                    }
                    if (Tab->remote_ && !Video) {
                        if (hosted_ && Tab->pane_->ViewId() == "text") Tab->pane_->LockText();
                        if (!hosted_ && !Tab->input_.recoveryRecord_) Tab->remoteBase_ = Tab->session_->NativeText();
                        Tab->pane_->AttachRemote(Tab->remote_, hosted_, Tab->input_);
                    }
                    Tab->pane_->SetClipboardBroker(clipboardBroker_);
                    if (auto Position = std::exchange(Tab->cleanRestoreState_, std::nullopt)) Tab->pane_->RestoreTextPosition(*Position);
                    // D11: a PDF's page, zoom and in-page scroll; an EPUB reader's recorded locator.
                    if (const auto Position = std::exchange(Tab->restorePosition_, QJsonObject{}); !Position.isEmpty()) {
                        if (Tab->pane_->ViewId() == "pdf") { auto Request = Position; Request["action"] = "pdf.position"; Tab->pane_->Execute(Request); }
                        else if (Tab->pane_->IsEpub()) Tab->pane_->LocateEpub(Position["locator"].toString());
                    }
                    if(auto Restore=std::exchange(Tab->restore_,std::nullopt)) {
                        if(Restore->pdfPage_>0)Tab->pane_->Execute({{"action","pdf.page"},{"page",Restore->pdfPage_-1}});
                        if(!Restore->markdownView_.isEmpty()&&Tab->pane_->IsMarkdown())Tab->pane_->RunViewCommand("markdown."+Restore->markdownView_);
                        if(!Restore->markdownView_.isEmpty()&&Tab->pane_->IsRst())Tab->pane_->RunViewCommand("rst."+Restore->markdownView_);
                        if(Restore->imageMode_=="webtoon"||Restore->imageMode_=="comic")Tab->pane_->Execute({{"action","reading.mode"},{"mode",Restore->imageMode_=="webtoon"?2:1}});
                        if(Restore->epubMode_=="edit"&&!hosted_)Tab->pane_->Execute({{"action","epub.edit.begin"}});
                    }
                    if(const int Line=std::exchange(Tab->openLine_,0);Line>0)Tab->pane_->GoToLine(Line);
                    recordRecent(Tab);
                    if(auto* Input=Tab->pane_->InputWidget()){if(hosted_&&Tab->pane_->ViewId()=="text")Input->setAttribute(Qt::WA_NativeWindow);Input->installEventFilter(this);for(auto* Child:Input->findChildren<QWidget*>())Child->installEventFilter(this);}
                }
            }
            if(active()==Tab&&Tab->session_->Snapshot().lifecycle_==DocumentLifecycle::Ready){
                if(Tab->input_.viewId_=="image")findChild<ImageFullscreen*>("imageFullscreen")->Restore();
                setFocusProxy(Tab->pane_->InputWidget());
                const auto Native = reinterpret_cast<HWND>(winId());
                // A visible embedded preview loads while the file panel keeps
                // keyboard ownership. Only refocus after the user entered it.
                const bool MayFocus = !PreviewKeepsPanelKeyboard(this);
                if (MayFocus && (!hosted_ || IsWindowVisible(Native))) Tab->pane_->Focus();
            }
            if (!restoredActive_.isEmpty() && IsIdle()) {
                if (auto Active = find(restoredIds_.value(restoredActive_))) activate(Active);
                restoredActive_.clear();
            }
            update(); tryFinishClose();
            if (Tab->hostSlot_ && Tab->remote_ && !pendingHostOpen_.isEmpty())
                QTimer::singleShot(0, this, &DocumentWorkspaceWidget::Checkpoint);
        });
        auto Recovery = recovery_;
        // The pane may still have its construction size while the worker starts.
        // Size a fitted preview for the window it will actually be shown in.
        const QSize PreviewBounds = (Tab->pane_->size().expandedTo(size()) * Tab->pane_->devicePixelRatioF())
            .expandedTo(QSize(256, 256)).boundedTo(QSize(4096, 4096));
        const bool DetectChapter = !property("hc.quickPreview").toBool() && Tab->temporarySource_.isEmpty();
        // Keep hosted Markdown source hidden until rendering completes.
        // Plain text also goes straight to its final control.
        const bool AllowTextPreview = !hosted_ || !IsPlainTextOrMarkdown(QFileInfo(Path).suffix().toLower());
        LargeTextOptions Large(!Tab->largeTextConfirmed_);
        // Quick view shows the beginning at once instead of asking; its notice offers the whole file.
        Large.prefix_ = property("hc.quickPreview").toBool() && !Tab->largeTextConfirmed_;
        Large.longLines_ = Tab->longLinesConfirmed_;
        if (!Tab->remote_) Tab->readPrefix_["videoSettings"] = appliedPreferences_["video"];
        const bool TakePip = Tab->videoHandoff_.contains("takePip") && !Tab->videoHandoff_["pipKey"].toString().isEmpty();
        Watcher->setFuture(QtConcurrent::run([Path, Cancellation, RecoveryPath, Recovery, Progress, FirstPreview, PreviewBounds, Private=qApp->property("privateReading").toBool(), DetectChapter, AllowTextPreview, AutoRestore=Tab->hotExitRestore_, Network=!Tab->viewer_.networkPath_.isEmpty(), CopyOnly=Tab->viewer_.copyOnly_, Baseline=Tab->recoveryBaseline_, Unlimited=hosted_, Override=Tab->encodingOverride_, Large, Remote=Tab->remote_, Confirmed=Tab->largeTextConfirmed_, TakePip, ReadPrefix=Tab->remote_ ? QJsonObject{} : std::exchange(Tab->readPrefix_, {})]()->storage::Result<TextInput> {
            const auto Read=[&]()->storage::Result<TextInput> {
                storage::OperationContext Context; Context.stopToken_ = Cancellation->get_token(); Context.progressClock_ = std::make_shared<storage::ProgressClock>(std::chrono::seconds(30));
                if (Private) Context.contentCache_.emplace().privateReading_ = true;
                Context.reportProgress_=[Progress](const storage::OperationContext::Progress& P){
                    QJsonObject State{{"bytesDone",qint64(P.bytesDone_)},{"itemsDone",qint64(P.itemsDone_)},{"itemsTotal",qint64(P.itemsTotal_)}};
                    if(P.bytesTotal_)State["bytesTotal"]=qint64(*P.bytesTotal_);
                    std::lock_guard Lock(Progress->mutex_);Progress->preparation_=State;
                };
                if (!RecoveryPath.isEmpty()) {
                    auto Record = Recovery->Restore(RecoveryPath.toStdString(), Context); if (!Record.HasValue()) return storage::Result<TextInput>{Record.Failure()};
                    // The text was open for editing when it was preserved, so its long lines stay whole.
                    LargeTextOptions Whole; Whole.longLines_ = true;
                    const auto Attach = [&Record, &Context](storage::Result<TextInput> Input)->storage::Result<TextInput> {
                        if (!Record.Value().native_ || AttachRecoveredText(Input.Value(), *Record.Value().native_, Context)) return Input;
                        if (auto Stop = Context.Check({"document-recovery"})) return *Stop;
                        return storage::Error{storage::ErrorCategory::Unavailable, "document-memory"};
                    };
                    if (auto Stop = Context.Check({"document"})) return storage::Result<TextInput>{*Stop};
                    const auto OriginalFile = [&](bool Text) -> storage::Result<TextInput> {
                        const auto Origin = QString::fromStdString(Record.Value().document_.source_.localPath_);
                        if (CopyOnly) return viewerRecovery::Failure("document-network-original-unavailable");
                        if (Network) {
                            auto Result = readNetworkOriginal(Origin, Override, Whole, Context.stopToken_);
                            Progress->networkChanged_ = Result.HasValue();
                            return Result;
                        }
                        if (Text) return ReadDocumentFile(Origin, Context, Unlimited, {}, {}, {}, {}, false, Override, Whole);
                        return ReadDocumentFile(Origin, Context, Unlimited);
                    };
                    if (Record.Value().text_ && AutoRestore && !RemotePath(QString::fromStdString(Record.Value().document_.source_.localPath_))
                        && !Record.Value().text_->untitled_
                        && !Record.Value().text_->baselineSha256_.empty() && Record.Value().document_.source_.sourceToken_.empty()) {
                        auto Original = OriginalFile(true);
                        if (Original.HasValue() && Original.Value().viewId_ == "text" && Original.Value().hash_.toHex().toStdString() == Record.Value().text_->baselineSha256_) {
                            Original.Value().recoveryRecord_ = Record.Value(); Original.Value().recoveryOriginalMatched_ = true; return Attach(std::move(Original));
                        }
                    }
                    // D10: a HotExit PDF snapshot reattaches to an unchanged original. The view shows the preserved
                    // annotations; the record keeps the original bytes as the clean baseline (load() marks it dirty).
                    if (!Record.Value().text_ && Record.Value().viewId_ == "pdf" && AutoRestore && !Baseline.isEmpty()
                        && !RemotePath(QString::fromStdString(Record.Value().document_.source_.localPath_))
                        && Record.Value().document_.source_.sourceToken_.empty() && !Record.Value().document_.source_.localPath_.empty()) {
                        auto Original = OriginalFile(false);
                        if (Original.HasValue() && Original.Value().viewId_ == "pdf" && QString::fromLatin1(Original.Value().hash_.toHex()) == Baseline) {
                            auto Preserved = Record.Value(); const auto Annotated = QByteArray::fromStdString(Preserved.bytes_);
                            Preserved.bytes_ = Original.Value().pdfBacking_ ?
                                "pdf:" + Original.Value().hash_.toHex().toStdString() : Original.Value().bytes_.toStdString();
                            Original.Value().pdfBacking_.reset();
                            Original.Value().bytes_ = Annotated;
                            Original.Value().recoveryRecord_ = std::move(Preserved); Original.Value().recoveryOriginalMatched_ = true; return Original;
                        }
                    }
                    // The copy's extension selects the view: a Markdown record comes back as Markdown (txt · md · markdown).
                    auto Copy = Path;
                    if (Record.Value().text_ && QFileInfo(Path).fileName().startsWith("restored-")) {
                        const auto Suffix = QString::fromStdString(Record.Value().text_->suffix_);
                        if (QStringList{"txt", "md", "markdown", "htm", "html", "rst"}.contains(Suffix)) Copy = QFileInfo(Path).dir().filePath(QFileInfo(Path).completeBaseName() + "." + Suffix);
                    }
                    if (!StoreRecovered(Copy, Record.Value(), Context)) return storage::Result<TextInput>{storage::Error{storage::ErrorCategory::Unavailable, "document-recovery-copy"}};
                    auto Input = ReadDocumentFile(Copy, Context, Unlimited, {}, {}, {}, {}, false, Override, Whole);
                    if (Input.HasValue()) {
                        Input.Value().recoveryOrigin_ = Record.Value().document_.source_;
                        if (Record.Value().text_ || (AutoRestore && Record.Value().viewId_ == "pdf")) Input.Value().recoveryRecord_ = Record.Value();
                        if (Record.Value().text_) return Attach(std::move(Input));
                    }
                    return Input;
                }
                if (Network && AutoRestore) return readNetworkOriginal(Path, Override, Large, Context.stopToken_);
                const auto Notify = [Progress, FirstPreview] {
                    if (!Progress->published_.exchange(true)) FirstPreview->finish();
                };
                std::function<void(QString)> TextPreview;
                if (AllowTextPreview) {
                    TextPreview = [Progress, Notify](QString Text) {
                        { std::lock_guard Lock(Progress->mutex_); Progress->text_ = std::move(Text); }
                        Notify();
                    };
                }
                if (Remote) return Remote->Read(Context, Unlimited, Confirmed, Large, Override);
                // PIP 호스트가 재생 사본을 보유한다. 원래 임시 경로가 이미 없어도 먼저 인수한다.
                if (TakePip) {
                    TextInput Video;
                    Video.path_ = Path;
                    Video.viewId_ = "video";
                    Video.hash_ = hc::crypto::Sha256::Hash(Path.toUtf8());
                    return Video;
                }
                auto Input = ReadDocumentFile(Path, Context, Unlimited, [Progress, Notify](QImage Image) {
                    {std::lock_guard Lock(Progress->mutex_);Progress->image_=std::move(Image);}
                    Notify();
                }, PreviewBounds, std::move(TextPreview), ReadPrefix, true, Override, Large);
                // Keep the original file and hash for the host. Only the reader
                // uses the folder as its book and reading history key.
                if (DetectChapter && Input.HasValue() && Input.Value().viewId_ == "image" && !Input.Value().book_) {
                    auto& Image = Input.Value();
                    Image.book_ = DetectImageChapter(Image.path_, Context);
                    if (auto Stop = Context.Check({"document"})) return *Stop;
                    if (Image.book_ && AutoRestore) Image.book_->selectedPage_ = -1;
                }
                return Input;
            };
            return Read();
        })); update();
    }
    QJsonObject DocumentWorkspaceWidget::prepareSave(const std::shared_ptr<Tab>& Tab)
    {
        if(Tab&&Tab->pane_->IsProcessDocument())return Error(Tab->pane_->IsEpub()?"epub-read-only":"document-edit-in-hypereditor");
        if (!Tab || Tab->loading_ || Tab->navigating_ || Tab->choosingSavePath_ || Tab->saving_ || Tab->composingSave_ || !Tab->pendingToken_.isEmpty()) return Error("document-save-busy-or-unavailable");
        if (!Tab->broker_ || Tab->sourceToken_.isEmpty()) return Error("document-source-token-required");
        const auto Native = Tab->session_->NativeText();
        auto Started = Native ? Tab->session_->SaveTextSnapshot({SaveDisposition::Original, Tab->path_.toUtf8().toStdString()}, Tab->Revision(), *Native)
            : Tab->session_->Save({SaveDisposition::Original, Tab->path_.toUtf8().toStdString()});
        if (!Started.HasValue()) return Error(QString::fromStdString(Started.Failure().code_));
        Tab->pending_ = Started.Value();
        // Compatibility command replies are synchronous, but native text already owns exact encoded chunks.
        const auto Exported = [&]() -> storage::Result<QByteArray> {
            if (!Native) return Tab->pane_->Export(Tab->path_);
            if (const auto Failure = Native->SerializationError(); !Failure.empty())
                return storage::Error{storage::ErrorCategory::InvalidRequest, Failure};
            return QByteArray{};
        }();
        Tab->pendingBytes_ = Exported.HasValue() ? Exported.Value() : QByteArray{};
        if (!Exported.HasValue() || (!hosted_ && Tab->pane_->ViewId() != "pdf" && Tab->pendingBytes_.size() > DocumentByteLimit)) {
            const auto Failure = Exported.HasValue() ? storage::Error{storage::ErrorCategory::BudgetExceeded, "document-save-byte-budget"} : Exported.Failure();
            Tab->session_->CompleteSave(*Tab->pending_, {false, {}, Failure});
            Tab->pending_.reset(); Tab->pendingBytes_.clear(); return Error(QString::fromStdString(Failure.code_));
        }
        Tab->pendingToken_ = QUuid::createUuid().toString(QUuid::Id128);
        if (Native) {
            hc::crypto::Sha256 Hash;
            Native->ForEachSerialized([&](std::string_view Part) {
                Hash.AddData(QByteArrayView(Part.data(), Part.size()));
                return true;
            });
            Tab->pendingHash_ = Hash.Result().toHex();
        } else Tab->pendingHash_ = hc::crypto::Sha256::Hash(Tab->pendingBytes_).toHex();
        auto Result = QJsonObject{{"saveToken", Tab->pendingToken_}, {"sourceToken", Tab->sourceToken_},
            {"documentId", Tab->id_}, {"generation", QString::number(Tab->pending_->generation_)},
            {"revision", QString::number(Tab->pending_->revision_)}, {"byteLength", QString::number(Tab->pendingSize())},
            {"sha256", QString::fromLatin1(Tab->pendingHash_)}};
        if (Tab->pendingSize() <= HostChunkLimit) {
            const auto Bytes = Native ? QByteArray::fromStdString(Native->SerializedRange(0, HostChunkLimit)) : Tab->pendingBytes_;
            Result["bytes"] = QString::fromLatin1(Bytes.toBase64());
        }
        return Result;
    }
    void DocumentWorkspaceWidget::prepareSaveAsync(const std::shared_ptr<Tab>& Tab)
    {
        if (!Tab || !Tab->session_->NativeText()) {
            const auto Result = prepareSave(Tab);
            if (Tab && Result.contains("error")) Tab->error_ = Result["error"].toString();
            update(); return;
        }
        if (Tab->loading_ || Tab->navigating_ || Tab->choosingSavePath_ || Tab->saving_ || Tab->composingSave_ || !Tab->pendingToken_.isEmpty()) return;
        if (!Tab->broker_ || Tab->sourceToken_.isEmpty()) { Tab->error_ = "document-source-token-required"; update(); return; }
        const auto Snapshot = *Tab->session_->NativeText();
        auto Started = Tab->session_->SaveTextSnapshot({SaveDisposition::Original, Tab->path_.toUtf8().toStdString()}, Tab->Revision(), Snapshot);
        if (!Started.HasValue()) { Tab->error_ = QString::fromStdString(Started.Failure().code_); update(); return; }
        const auto Ticket = Started.Value();
        Tab->pending_ = Ticket; Tab->saving_ = true; Tab->error_.clear();
        Tab->cancellation_ = std::make_shared<std::stop_source>();
        const auto Cancellation = Tab->cancellation_;
        struct Prepared { QByteArray hash_; std::optional<storage::Error> error_; };
        auto* Watcher = new QFutureWatcher<Prepared>(this);
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Tab, Watcher, Ticket, Cancellation] {
            auto Result = Watcher->result(); Watcher->deleteLater(); Tab->saving_ = false;
            if (Tab->closed_ || Tab->session_->Snapshot().generation_ != Ticket.generation_) return;
            if (Cancellation->stop_requested()) Result.error_ = storage::Error{storage::ErrorCategory::Cancelled, "cancelled"};
            if (Result.error_) {
                Tab->session_->CompleteSave(Ticket, {false, {}, Result.error_});
                Tab->pending_.reset(); Tab->error_ = QString::fromStdString(Result.error_->code_);
            } else {
                Tab->pendingBytes_.clear(); Tab->pendingHash_ = std::move(Result.hash_);
                Tab->pendingToken_ = QUuid::createUuid().toString(QUuid::Id128);
            }
            update(); tryFinishClose();
        });
        Watcher->setFuture(QtConcurrent::run([Snapshot, Cancellation] {
            Prepared Result;
            if (const auto Error = Snapshot.SerializationError(); !Error.empty())
                Result.error_ = storage::Error{storage::ErrorCategory::InvalidRequest, Error};

            else if (!Cancellation->stop_requested()) {
                hc::crypto::Sha256 Hash;
                const bool Complete = Snapshot.ForEachSerialized([&](std::string_view Part) {
                    if (Cancellation->stop_requested()) return false;
                    Hash.AddData(QByteArrayView(Part.data(), Part.size()));
                    return true;
                });
                if (Complete) Result.hash_ = Hash.Result().toHex();
            }
            return Result;
        }));
        update();
    }
    void DocumentWorkspaceWidget::save(const std::shared_ptr<Tab>& Tab, const QString& Destination, bool Overwrite, bool SaveEpubOriginal)
    {
        if(Tab&&Tab->pane_->IsProcessDocument()&&!Tab->pane_->CanEditEpub()){Tab->error_=Tab->pane_->IsEpub()?"epub-read-only":"document-edit-in-hypereditor";update();return;}
        if (!Tab || Tab->loading_ || Tab->navigating_ || Tab->choosingSavePath_ || !Tab->pendingToken_.isEmpty() || Destination.isEmpty()) return;
        // Only the beginning was read; a save would cut the file off there.
        if (Tab->input_.prefixTotal_ >= 0) { Tab->error_ = "document-text-partial"; update(); return; }
        if(Tab->pane_->InputWidget() && Tab->pane_->InputWidget()->property("epubSourceComposing").toBool()) {
            if(!Tab->composingSave_) {
                Tab->composingSave_=true;const auto Generation=Tab->session_->Snapshot().generation_;
                QTimer::singleShot(30,this,[this,Tab,Destination,Overwrite,SaveEpubOriginal,Generation]{
                    if(!Tab->composingSave_ || Tab->closed_ || Tab->session_->Snapshot().generation_!=Generation)return;
                    Tab->composingSave_=false;save(Tab,Destination,Overwrite,SaveEpubOriginal);
                });
            }
            return;
        }
        // absoluteFilePath is lexical. Canonical/identity probes may block on SMB
        // or redirected drives and are performed by the captured encoder/writer.
        const auto Key = [](const QString& Path) {
            return RemotePath(Path) ? Path : QFileInfo(Path).absoluteFilePath().toCaseFolded();
        };
        const bool Original = Key(Destination) == Key(Tab->path_);
        if (Original && ((Tab->pane_->IsEpub() && (!SaveEpubOriginal || hosted_)) || !Tab->originalSave_ || Tab->broker_ || Tab->recovered_)) { Tab->error_ = "document-original-save-unavailable"; update(); return; }
        const auto Target = Key(Destination);
        for(const auto& Other:documents_)if(Other!=Tab && Other->activeSave_ && Key(Other->activeSave_->destination_)==Target){
            Tab->error_="document-save-target-busy";update();return;
        }
        auto Request=std::make_shared<LocalSave>();Request->destination_=Destination;Request->original_=Original;Request->overwrite_=Overwrite;
        Request->textSnapshot_ = Tab->session_->NativeText();
        if (!Request->textSnapshot_) Request->content_=Tab->session_->Text();
        Request->revision_=Tab->Revision();
        const auto Capture=[&]{
            std::optional<QByteArray> Content;std::optional<storage::Error> ContentError;
            if(Tab->pane_->ViewId()=="text" && !Request->textSnapshot_){Content=QByteArray::fromStdString(Request->content_);ContentError=Tab->serializationError_;}
            return Tab->pane_->CaptureSave(Destination,Original && SaveEpubOriginal,std::move(Content),std::move(ContentError));
        };
        if(Tab->saving_) {
            if(!Tab->activeSave_ || Tab->activeSave_->destination_!=Destination || Tab->activeSave_->overwrite_!=Overwrite){Tab->error_="document-save-target-busy";update();return;}
            // A repeated request supersedes the single queued snapshot, including
            // an undo back to the in-flight content. No unrequested typing is saved.
            if(Request->textSnapshot_ && Tab->activeSave_->textSnapshot_
                ? Request->textSnapshot_->SameSerializedRoot(*Tab->activeSave_->textSnapshot_)
                : !Request->textSnapshot_ && !Tab->activeSave_->textSnapshot_ && Request->content_==Tab->activeSave_->content_)Tab->queuedSave_.reset();
            else {Request->encoder_=Capture();Tab->queuedSave_=std::move(Request);}
            update();return;
        }
        Request->encoder_=Capture();
        startSave(Tab,std::move(Request));
    }
    void DocumentWorkspaceWidget::startSave(const std::shared_ptr<Tab>& Tab,std::shared_ptr<LocalSave> Request)
    {
        const auto Destination=Request->destination_;
        const bool ExportOnly=Tab->pane_->ViewState().contains("reading");
        std::optional<SaveTicket> Ticket;
        if(!ExportOnly) {
            SaveRequest Save{Request->original_?SaveDisposition::Original:SaveDisposition::SaveAs,Destination.toUtf8().toStdString()};
            auto Started = Request->textSnapshot_ ? Tab->session_->SaveTextSnapshot(std::move(Save), Request->revision_, *Request->textSnapshot_)
                : Tab->session_->SaveSnapshot(std::move(Save),Request->revision_,Request->content_);
            if(!Started.HasValue()){Tab->error_=QString::fromStdString(Started.Failure().code_);update();return;}
            Ticket=Started.Value();
        }
        const auto Expected=Request->original_?storage::DestinationExpectation{true,Tab->input_.source_.id_.revision_}:storage::DestinationExpectation{};
        const auto Hash=Request->original_?Tab->input_.hash_:QByteArray{};
        auto Remote = RemotePath(Destination) ? Tab->remote_ : nullptr;
        if (!Remote) externalWatcher_->beginSelfWrite(Destination);
        Tab->activeSave_=Request;Tab->saving_=true;Tab->error_.clear();Tab->cancellation_=std::make_shared<std::stop_source>();
        {
            const auto Name=QFileInfo(Destination).fileName();
            const bool Converted=Tab->pane_->ViewId()=="text" && CanonicalEncodingName(Tab->pane_->SaveEncoding())!=CanonicalEncodingName(Tab->input_.encoding_);
            Tab->progress_={Tab->pane_->IsEpub()?DocumentProgress::Kind::EpubSave:DocumentProgress::Kind::Save,Tab->id_+":save:"+QUuid::createUuid().toString(QUuid::Id128),
                Converted?tr("저장 중 · %1 (%2로 변환)").arg(Name,EncodingInfo(Tab->pane_->SaveEncoding()).label_):tr("저장 중 · %1").arg(Name),std::nullopt,std::nullopt,true};
            refreshProgress(Tab);
        }
        struct SaveProgress {std::atomic<qint64> done_{0},total_{0};};
        const auto Written=std::make_shared<SaveProgress>();
        struct Output {storage::Result<LocalSaveResult> result_;QByteArray bytes_;mrst::ExternalChangeWatcher::Fingerprint fingerprint_;};
        auto* Watcher=new QFutureWatcher<Output>(this);
        auto* SaveTimer=new QTimer(Watcher);SaveTimer->setInterval(50);
        connect(SaveTimer,&QTimer::timeout,this,[this,Tab,Written]{
            const auto Total=Written->total_.load();if(Total<=0 || Tab->progress_.kind_!=DocumentProgress::Kind::Save)return;
            Tab->progress_.fraction_=double(qMin(Written->done_.load(),Total))/double(Total);refreshProgress(Tab);
        });SaveTimer->start();
        connect(Watcher,&QFutureWatcherBase::finished,this,[this,Tab,Watcher,Request,Ticket,Destination,ExportOnly,SaveTimer]{
            SaveTimer->stop();
            auto Output=Watcher->result();auto& Result=Output.result_;Watcher->deleteLater();Tab->saving_=false;Tab->activeSave_.reset();
            {
                const bool Saved=Result.HasValue() && Result.Value().receipt_.destinationCommitted_;
                const bool Cancelled=!Result.HasValue() && Result.Failure().category_==storage::ErrorCategory::Cancelled;
                const bool Waiting = Tab->remote_ && Request->original_ && !Tab->retryingSave_
                    && !Result.HasValue() && RetryConnection(Result.Failure());
                finishProgress(Tab,Saved,Saved||Cancelled||Waiting?QString():Result.HasValue()?QStringLiteral("document-not-committed"):QString::fromStdString(Result.Failure().code_));
            }
            const bool Committed=Result.HasValue() && Result.Value().receipt_.destinationCommitted_;
            if (!RemotePath(Destination)) {
                if(Committed && !ExportOnly)externalWatcher_->endSelfWrite(Destination,Output.fingerprint_);
                else externalWatcher_->endSelfWrite(Destination,false);
            }
            if(Tab->closed_)return;
            if(Ticket) {
                DocumentSaveResult Completion;
                if(!Result.HasValue())Completion.error_=Result.Failure();
                else {
                    Completion.committed_=Committed;Completion.cleanupErrors_=Result.Value().receipt_.cleanupErrors_;
                    Completion.source_=SourceIdentity{Result.Value().source_,{},Destination.toUtf8().toStdString(),{},(RemotePath(Destination) || Result.Value().source_.id_.revision_.has_value()) && !(Result.Value().source_.attributes_ & 1u)};
                }
                if(!Tab->session_->CompleteSave(*Ticket,std::move(Completion)))return;
                verifyTextEquality(Tab);
            }
            const auto ClearRetry = qScopeGuard([Tab] { Tab->retryingSave_ = false; });
            if(!Committed) {
                if (Tab->remote_ && Request->original_ && !Result.HasValue())
                    remoteFailure(Tab, Result.Failure());
                Tab->error_=Result.HasValue()?"document-not-committed":QString::fromStdString(Result.Failure().code_);
                Tab->pane_->ReportSaveFailure(QByteArray::fromStdString(Request->content_),Tab->error_);
                // A failed/conflicting write never starts a queued write blindly.
                Tab->queuedSave_.reset();Tab->closeAfterSave_=false;closingWorkspace_=false;
                if (hotExitClosing_) cancelHotExitClose(Tab->error_);
            } else if(!ExportOnly) {
                Tab->error_.clear();
                Tab->pane_->CommitSaved(Destination,Output.bytes_,QByteArray::fromStdString(Request->content_),Result.Value().hash_,!Tab->Dirty());
                // Save As into another folder: untitled documents start there next time.
                if(!RemotePath(Destination) && (!Tab->temporarySource_.isEmpty() || Tab->remote_ || QFileInfo(Tab->path_).absolutePath()!=QFileInfo(Destination).absolutePath()))
                    RememberSaveFolder(Destination);
                // The document now has a file of its own: drop the untitled name and the temporary source.
                if(!Tab->temporarySource_.isEmpty()){
                    if(QFileInfo(Tab->temporarySource_).absoluteFilePath().compare(QFileInfo(Destination).absoluteFilePath(),Qt::CaseInsensitive)!=0)QFile::remove(Tab->temporarySource_);
                    Tab->temporarySource_.clear();
                }
                Tab->untitledNumber_=0;Tab->suggestedSavePath_.clear();Tab->temporary_=false;
                Tab->path_=Destination;Tab->displayName_.clear();Tab->input_.source_=Result.Value().source_;Tab->input_.hash_=Result.Value().hash_;
                if (Tab->remote_) {
                    if (RemotePath(Destination)) {
                        auto& Doc = *Tab->remote_;
                        Doc.path_ = Destination;
                        Doc.entry_ = Tab->input_.source_;
                        Tab->remoteBase_ = Request->textSnapshot_;
                        Doc.display_ = remote::Display(*remote::Parse(Destination), {}, Doc.server_.charset_, true).mid(1);
                        Tab->displayName_ = QDir::fromNativeSeparators(Doc.display_).section('/', -1);
                        Doc.observed_ = QDateTime::currentMSecsSinceEpoch();
                    } else {
                        Tab->remote_.reset();
                        Tab->remoteBase_.reset();
                        Tab->dock_->setIcon({});
                        if (auto* Button = Tab->pane_->findChild<QPushButton*>("documentRemoteServer")) Button->deleteLater();
                    }
                }
                Tab->originalAuthority_=true;Tab->originalSave_=(RemotePath(Destination) || Result.Value().source_.id_.revision_.has_value()) && !(Result.Value().source_.attributes_ & 1u);
                Tab->recoveryNotice_.clear();
                if (!Tab->viewer_.detached_) Tab->viewer_.networkPath_.clear();
                Tab->recovered_=false;Tab->recoveredName_.clear();Tab->broker_=false;Tab->sourceToken_.clear();
                Tab->checkpointedRevision_=std::numeric_limits<std::uint64_t>::max();
                // The file no longer holds the text it was read from. A base file that exists stays in use.
                Tab->recoveryOriginal_.reset();
                Tab->recordRetry_={};Tab->baseRetry_={};
                cleanupRecovery(Tab,Ticket->revision_);
                recordRecent(Tab);
            }
            if(Committed && !Result.Value().receipt_.cleanupErrors_.empty())Tab->error_="document-saved-cleanup-warning";
            if(Committed && Tab->queuedSave_) {
                auto Next=std::exchange(Tab->queuedSave_,{});
                // Save As has adopted its destination; the next write must use the
                // just-committed identity/hash, never overwrite a newly changed file.
                Next->original_=true;Next->overwrite_=false;
                if(Tab->originalSave_ && Tab->error_.isEmpty()){startSave(Tab,std::move(Next));return;}
                Tab->closeAfterSave_=false;closingWorkspace_=false;
            }
            if(Committed && Tab->closeAfterSave_ && !Tab->Dirty())retire(Tab,true);
            else Tab->closeAfterSave_=false;
            update();tryFinishClose();
        });
        const bool Image=Tab->pane_->ViewId()=="image";
        const auto Cancellation=Tab->cancellation_;
        if (Remote && (!Remote->server_.client_ || (Remote->open_ && Remote->open_->result_.isFinished()
            && Remote->open_->result_.result().kind_ != remote::Kind::Response)))
            Tab->remote_ = Remote = RemoteDocument::Start(this, Remote->path_, {}, Cancellation->get_token());
        Watcher->setFuture(QtConcurrent::run([Request,Expected,Hash,Cancellation,Image,Remote,Replace=bool(Tab->overwriteRevision_),Original=Tab->overwriteRevision_.value_or(Tab->input_.source_),Unlimited=hosted_ || Tab->pane_->ViewId()=="pdf",Written]() mutable ->Output {
            try {
                storage::OperationContext Context;Context.stopToken_=Cancellation->get_token();Context.progressClock_=std::make_shared<storage::ProgressClock>(std::chrono::seconds(150));
                Context.reportProgress_=[Written](const storage::OperationContext::Progress& P){if(P.bytesTotal_){Written->total_=qint64(*P.bytesTotal_);Written->done_=qint64(P.bytesDone_);}};
                if (Remote && Remote->open_) {
                    auto Reply = Remote->open_->result_.result();
                    if (Reply.kind_ != remote::Kind::Response) {
                        auto Why = remote::Error::Parse(Reply.Fields());
                        auto Code = Why ? Why->code_.toStdString() : "link.failed";
                        if (Code == "name.invalid" && Remote->name_ == Remote->server_.id_) Code = "profile.missing";
                        return {storage::Error{storage::ErrorCategory::Unavailable, Code}, {}};
                    }
                }
                if (Request->textSnapshot_) {
                    if (Remote) return {Remote->Save(Request->destination_, Original, Hash, Request->textSnapshot_, {}, Context, Replace), {}};
                    auto Result = SaveTextFile(Request->destination_, *Request->textSnapshot_, Expected, Hash, Context, Request->overwrite_);
                    const auto Fingerprint = Result.HasValue() ? mrst::ExternalChangeWatcher::fingerprintOf(Request->destination_)
                        : mrst::ExternalChangeWatcher::Fingerprint{};
                    return {std::move(Result), {}, Fingerprint};
                }
                auto Encoded=Request->encoder_(Context);if(!Encoded.HasValue())return {Encoded.Failure(),{}};
                auto Bytes=std::move(Encoded.Value());
                if(auto Stop=Context.Check({"document"}))return {*Stop,{}};
                if (Remote) return {Remote->Save(Request->destination_, Original, Hash, {}, Bytes, Context, Replace), std::move(Bytes)};
                auto Result=SaveTextFile(Request->destination_,Bytes,Expected,Hash,Context,Image,Unlimited,Request->overwrite_);
                const auto Fingerprint=Result.HasValue()?mrst::ExternalChangeWatcher::fingerprintOf(Request->destination_):mrst::ExternalChangeWatcher::Fingerprint{};
                return {std::move(Result),std::move(Bytes),Fingerprint};
            } catch(const std::exception&) {return {storage::Error{storage::ErrorCategory::Unavailable,"document-save-worker-failed"},{}};}
        }));update();
    }
    void DocumentWorkspaceWidget::remoteFailure(const std::shared_ptr<Tab>& Tab, storage::Error Failure)
    {
        if (!Tab->remote_ || Tab->closed_ || !Tab->Dirty() || Failure.category_ == storage::ErrorCategory::Cancelled) return;
        const auto Doc = Tab->remote_;
        const auto UserSave = [this, Tab] {
            if (Tab->closed_) return;
            activate(Tab);
            findChild<QAction*>("saveDocumentAs")->trigger();
        };
        Checkpoint();
        if (!Tab->retryingSave_ && RetryConnection(Failure)) {
            if (Tab->reconnect_) return;
            auto *Bar = new fm::ui::ConnectionBand(Tab->pane_);
            Tab->reconnect_ = Bar;
            Bar->setObjectName("remoteReconnect");
            auto *Row = new QHBoxLayout(Bar);
            Row->setContentsMargins(16, 8, 16, 8);
            Row->setSpacing(16);
            auto *Dot = new QLabel;
            Dot->setPixmap(fm::ui::statusDot(Bar, fm::style::Token::Warn));
            Row->addWidget(Dot);
            auto *Text = new QVBoxLayout;
            Text->setSpacing(0);
            auto *Title = new QLabel;
            Title->setTextFormat(Qt::PlainText);
            Title->setText(tr("%1에 다시 연결하는 중이라 아직 저장하지 못했습니다").arg(Doc->name_));
            auto Bold = Title->font(); Bold.setBold(true); Title->setFont(Bold);
            Text->addWidget(Title);
            auto *Note = new QLabel(tr("연결되면 자동으로 저장합니다. 그동안 계속 편집할 수 있습니다."));
            Note->setObjectName("remoteRecoveryStatus");
            Note->setFont(fm::style::pixelFont(QApplication::font(), 12));
            Note->setWordWrap(true);
            Text->addWidget(Note);
            Row->addLayout(Text, 1);
            auto *Local = new QPushButton(tr("이 PC에 저장…"));
            auto *Cancel = new QPushButton(tr("저장 취소"));
            Row->addWidget(Local);
            Row->addWidget(Cancel);
            static_cast<QVBoxLayout*>(Tab->pane_->layout())->insertWidget(0, Bar);
            Bar->show();
            const auto Stop = [Tab, Bar] {
                if (Tab->reconnect_ != Bar) return;
                Tab->reconnect_.clear();
                Bar->hide(); Bar->deleteLater();
            };
            connect(Cancel, &QPushButton::clicked, Bar, [this, Stop] { Stop(); update(); });
            connect(Local, &QPushButton::clicked, Bar, [Stop, UserSave] { Stop(); UserSave(); });
            // Capture again only once the connection is ready. Typing during reconnect is included.
            auto *Retry = new QTimer(Bar);
            Retry->setInterval(1200);
            connect(Retry, &QTimer::timeout, Bar, [this, Tab, Bar, Doc, Retry, Stop, Note] {
                if (Tab->closed_ || Tab->remote_ != Doc || !Tab->Dirty() || Tab->saving_) { Stop(); return; }
                Checkpoint();
                if (Tab->checkpointedRevision_ == Tab->Revision())
                    Note->setText(tr("연결되면 자동으로 저장합니다. 그동안 계속 편집할 수 있습니다. 편집한 내용은 이 PC의 복구 파일에도 보관했습니다."));
                Retry->stop();
                auto *Watch = new QFutureWatcher<storage::Result<storage::EntrySnapshot>>(Bar);
                connect(Watch, &QFutureWatcherBase::finished, Bar, [this, Tab, Bar, Doc, Retry, Watch, Stop] {
                    const auto Result = Watch->result();
                    Watch->deleteLater();
                    if (Tab->reconnect_ != Bar || Tab->closed_ || Tab->remote_ != Doc || !Tab->Dirty() || Tab->saving_) { Stop(); return; }
                    if (!Result.HasValue() && RetryConnection(Result.Failure())) {
                        Retry->start(qMin(10000, Retry->interval() * 2));
                        return;
                    }
                    Stop();
                    if (Result.HasValue()) { Tab->retryingSave_ = true; save(Tab, Tab->path_, false); }
                    else remoteFailure(Tab, Result.Failure());
                });
                Watch->setFuture(QtConcurrent::run([Server = Doc->server_, At = *remote::Parse(Doc->path_)] {
                    return Server.Stat(At, {});
                }));
            });
            Retry->start();
            return;
        }
        // Fetch current metadata away from the GUI. Overwrite is bound to this version.
        auto *Watcher = new QFutureWatcher<storage::Result<storage::EntrySnapshot>>(this);
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Tab, Doc, Failure, Watcher, UserSave] {
            auto Result = Watcher->result(); Watcher->deleteLater();
            if (Tab->closed_ || Tab->remote_ != Doc || !Tab->Dirty() || Tab->saving_) return;
            std::optional<storage::EntrySnapshot> Current;
            if (Result.HasValue()) Current = Result.Value();
            SaveIssue(this, *Doc, Failure, Current, Tab->remoteBase_.has_value(), [this, Tab, Doc, Current, UserSave](RemoteChoice Choice) {
                if (Tab->closed_ || Tab->remote_ != Doc || Tab->saving_) return;
                if (Choice == RemoteChoice::Local) UserSave();
                if (Choice == RemoteChoice::Compare && Current) mergeRemote(Tab, *Current);
                if (Choice == RemoteChoice::Replace && Current) {
                    Tab->overwriteRevision_ = Current;
                    save(Tab, Tab->path_, true);
                    Tab->overwriteRevision_.reset();
                }
                if (Choice == RemoteChoice::Rename) {
                    bool Ok = false;
                    auto Name = hc::ui::InputDialog::getText(this, tr("다른 이름으로 저장"), tr("새 파일 이름"), QLineEdit::Normal, documentName(*Tab), &Ok);
                    if (!Ok || Tab->closed_) return;
                    auto Bytes = remote::NameBytes(Name, Doc->server_.charset_);
                    auto Parent = remote::Parent(*remote::Parse(Doc->path_));
                    if (Parent && Bytes) if (auto Other = remote::Child(*Parent, *Bytes); Other && remote::Uri(*Other) != Doc->path_) {
                        save(Tab, remote::Uri(*Other), false);
                        return;
                    }
                    ShowShellError(tr("이 폴더에 쓸 수 있는 다른 파일 이름을 입력하세요."));
                }
            });
        });
        Watcher->setFuture(QtConcurrent::run([Server = Doc->server_, At = *remote::Parse(Doc->path_), Failure]() -> storage::Result<storage::EntrySnapshot> {
            // 인증 실패나 삭제된 연결은 속성을 다시 물어도 읽을 수 없다.
            if (Failure.code_ == "host.changed" || Failure.code_.starts_with("profile.") ||
                Failure.code_.starts_with("auth.")) return Failure;
            return Server.Stat(At, {});
        }));
    }

    // 비교가 끝나기 전 편집이나 서버 변경이 일어나면 결과로 덮지 않는다.
    void DocumentWorkspaceWidget::mergeRemote(const std::shared_ptr<Tab>& Tab, storage::EntrySnapshot Current)
    {
        if (!Tab->remoteBase_ || !Tab->session_->NativeText()) return;
        const auto Doc = Tab->remote_;
        const auto Revision = Tab->Revision();
        const auto Dir = std::make_shared<QTemporaryDir>(scratch::Session::Current().Template("merge"));
        const auto Base = Dir->filePath("base.txt"), Mine = Dir->filePath("editor.txt");
        const auto Theirs = Dir->filePath("server.txt"), Output = Dir->filePath("merged.txt");
        if (!Dir->isValid()) { ShowShellError(tr("비교에 쓸 임시 폴더를 만들지 못했습니다.")); return; }
        auto *Watch = new QFutureWatcher<storage::Result<TextInput>>(this);
        connect(Watch, &QFutureWatcherBase::finished, this, [=, this] {
            const auto Files = Watch->result(); Watch->deleteLater();
            if (Tab->closed_ || Tab->remote_ != Doc) return;
            if (!Files.HasValue()) { ShowShellError(tr("서버의 최신 파일을 비교할 수 없습니다. 다시 시도하세요.")); return; }
            auto *Process = new QProcess(this);
            connect(Process, &QProcess::errorOccurred, this, [this, Process](QProcess::ProcessError Error) {
                if (Error == QProcess::FailedToStart) { ShowShellError(tr("HyperCompare를 열지 못했습니다.")); Process->deleteLater(); }
            });
            connect(Process, &QProcess::finished, this, [=, this, Hold = Dir](int Code, QProcess::ExitStatus Status) {
                Process->deleteLater();
                if (Tab->closed_ || Tab->remote_ != Doc || Code || Status != QProcess::NormalExit || !QFileInfo::exists(Output)) return;
                QFile File(Output);
                if (!File.open(QIODevice::ReadOnly)) { ShowShellError(tr("비교 결과를 읽지 못했습니다.")); return; }
                const auto Bytes = File.readAll();
                auto Decoded = DecodeDocumentText(Bytes, "UTF-8");
                if (!Decoded.HasValue() || File.error() != QFile::NoError || Tab->Revision() != Revision || Tab->saving_) {
                    ShowShellError(tr("비교 결과를 적용할 수 없습니다. 현재 편집 내용을 확인하고 다시 비교하세요."));
                    return;
                }
                auto Applied = Handle({{"action", "replaceText"}, {"documentId", Tab->id_}, {"text", Decoded.Value().text_}});
                if (Applied.contains("error")) { ShowShellError(tr("비교 결과를 적용하지 못했습니다.")); return; }
                Tab->remoteBase_ = Files.Value().textSnapshot_;
                Tab->input_.source_ = Doc->entry_ = Files.Value().source_;
                Tab->input_.hash_ = Files.Value().hash_;
                save(Tab, Tab->path_, false);
            });
            Process->start(QCoreApplication::applicationDirPath() + "/HyperCompare.exe",
                {"-gui", "-wait", "-mode", "merge", "-file1", Mine, "-file2", Theirs, "-base", Base, "-output", Output});
        });
        Watch->setFuture(QtConcurrent::run([Copy = *Doc, Current, Original = *Tab->remoteBase_, Edited = *Tab->session_->NativeText(),
            Encoding = Tab->input_.encoding_, Dir, Base, Mine, Theirs]() mutable -> storage::Result<TextInput> {
            auto Fresh = Copy.Read({}, false, true, LargeTextOptions(false), Encoding);
            if (!Fresh.HasValue()) return Fresh;
            if (Fresh.Value().source_.id_.revision_ != Current.id_.revision_ || !Fresh.Value().textSnapshot_)
                return storage::Error{storage::ErrorCategory::StaleRevision, "save.changed"};
            const auto Put = [](const QString& Path, const TextSnapshot& Snapshot) {
                RecoverySnapshot Record;
                Record.native_ = Snapshot;
                Record.text_.emplace();
                return StoreRecovered(Path, Record, {});
            };
            if (!Put(Base, Original) || !Put(Mine, Edited) || !Put(Theirs, *Fresh.Value().textSnapshot_))
                return storage::Error{storage::ErrorCategory::Unavailable, "document-scratch-space"};
            return Fresh;
        }));
    }

    void DocumentWorkspaceWidget::cleanupRecovery(const std::shared_ptr<Tab>& Tab, std::uint64_t ThroughRevision)
    {
        if (Tab->checkpointing_) return; // Completion of that checkpoint performs the cleanup.
        auto Recovery = recovery_; auto* Watcher = new QFutureWatcher<storage::Result<storage::Unit>>(this); ++recoveryWorkers_;
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Tab] {
            if (!Watcher->result().HasValue()) Tab->error_ = "document-recovery-cleanup";
            Watcher->deleteLater(); --recoveryWorkers_; update(); tryFinishClose();
        });
        const auto Id = Tab->id_.toStdString(); const auto Generation = Tab->session_->Snapshot().generation_;
        const auto Original = Tab->hotExitRestore_ ? std::optional<RecoverySnapshot>{} : Tab->input_.recoveryRecord_;
        const auto Text = Tab->closed_ ? Tab->recoveryText_ : nullptr;
        auto Session = Tab->viewer_;
        // 분리한 사본을 닫거나 다른 이름으로 저장해도 서버와 비교할 때 쓸 보관본을 남긴다.
        if (Session.detached_ || Tab->error_ == "document-recovery-text-restore" || !Tab->everReady_) Session = {};
        const bool RemoveSession = Tab->closed_ && Session.lock_ && (Session.published_ || Tab->everReady_);
        Watcher->setFuture(QtConcurrent::run([Recovery, Id, Generation, ThroughRevision, Original, Text, Session, RemoveSession]()->storage::Result<storage::Unit> {
            // An open document keeps its base file for the next edits; a closed one leaves nothing behind.
            if (Text) Text->Close();
            auto Removed = Recovery->RemoveThrough(Id, Generation, ThroughRevision); if (!Removed.HasValue()) return Removed.Failure();
            if (RemoveSession && !Recovery->RemoveSession(Session.id_)) return viewerRecovery::Failure("document-hotexit-session-retire");
            if (!Session.previous_.isEmpty()) {
                auto Removed = Recovery->Drop({Session.previous_});
                if (!Removed.HasValue()) return Removed.Failure();
            }
            if (Original) return Recovery->RemoveThrough(Original->document_.id_, Original->document_.generation_, Original->document_.revision_);
            return storage::Unit{};
        }));
    }
    void DocumentWorkspaceWidget::resetRecoveryText(const std::shared_ptr<Tab>& Tab)
    {
        Tab->recordRetry_ = {}; Tab->baseRetry_ = {}; Tab->recoveryOriginal_.reset();
        if (!Tab->recoveryText_->Empty()) {
            // Closing waits for a write that is still running.
            Tab->recoveryText_->Cancel();
            static_cast<void>(QtConcurrent::run([Old = std::exchange(Tab->recoveryText_, std::make_shared<RecoveryTextState>())] { Old->Close(); }));
        }
        const auto& Input = Tab->input_; const auto& Text = Tab->session_->NativeText();
        // Decided by the bytes that were read: later checks compare size, time and SHA-256 with this file.
        if (!Text || Tab->remote_ || !Tab->originalAuthority_ || Input.hash_.isEmpty() || Input.prefixTotal_ >= 0 || Input.parts_) return;
        Tab->recoveryOriginal_ = RecoveryOriginal{Tab->path_.toStdString(), Input.hash_.toHex().toStdString(), Input.encoding_.toStdString(), Input.bom_,
            Input.source_.size_, Input.source_.modifiedUtcMs_, *Text};
    }
    void DocumentWorkspaceWidget::completeRecoveryText(const std::shared_ptr<Tab>& Tab)
    {
        if (Tab->closed_ || Tab->completingRecovery_ || Tab->recoveryText_->Complete() || !Tab->baseRetry_.Due()) return;
        Tab->completingRecovery_ = true;
        auto* Watcher = new QFutureWatcher<storage::Result<storage::Unit>>(this);
        const auto Text = Tab->recoveryText_;
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Tab, Watcher, Text] {
            const bool Written = Watcher->result().HasValue(); Watcher->deleteLater(); Tab->completingRecovery_ = false;
            // A reload or close meanwhile started over with another text.
            if (Tab->closed_ || Tab->recoveryText_ != Text) return;
            Tab->baseRetry_.Record(Written); update();
        });
        Watcher->setFuture(QtConcurrent::run([Recovery = recovery_, Text] { return Recovery->CompleteText(Text); }));
    }
    void DocumentWorkspaceWidget::compareSessionOriginal(const std::shared_ptr<Tab>& Tab)
    {
        auto& Session = Tab->viewer_;
        if (!Session.detached_ || !Tab->recovered_ || Session.comparison_ == "checking" || Session.baseline_.size() != 32) return;
        Session.comparison_ = "checking";
        update();
        auto* Watcher = new QFutureWatcher<QByteArray>(this);
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Tab, Watcher] {
            const auto Hash = Watcher->result();
            Watcher->deleteLater();
            if (Tab->closed_ || !Tab->recovered_) return;
            auto& Session = Tab->viewer_;
            Session.comparison_ = Hash.isEmpty() ? "unavailable" : Hash == Session.baseline_ ? "unchanged" : "changed";
            Tab->recoveryNotice_ = (Hash.isEmpty() ? tr("네트워크 원본을 확인할 수 없습니다.")
                : Hash == Session.baseline_ ? tr("원본은 편집을 시작할 때와 같습니다.") : tr("편집을 시작한 뒤 원본이 바뀌었습니다."))
                + "\n" + Session.networkPath_ + "\n" + tr("사본은 그대로 유지합니다. 이 항목을 누르면 다시 비교합니다.");
            update();
        });
        Watcher->setFuture(QtConcurrent::run([Path = Session.networkPath_] {
            QFile File(Path);
            hc::crypto::Sha256 Hash;
            return File.open(QIODevice::ReadOnly) && Hash.AddData(&File) ? Hash.Result() : QByteArray{};
        }));
    }

    bool DocumentWorkspaceWidget::viewerParkable(const std::shared_ptr<Tab>& Tab) const
    {
        if (!Tab || Tab->viewer_.detached_ || Tab->error_ == "document-recovery-text-restore" || !Tab->viewer_.lock_ || !hotExitEnabled() || !Tab->everReady_ || Tab->closed_
            || Tab->loading_ || Tab->navigating_ || Tab->remote_ || Tab->recovered_ || !Tab->temporarySource_.isEmpty()
            || Tab->input_.hash_.size() != 32 || Tab->input_.prefixTotal_ >= 0 || Tab->input_.parts_ || Tab->archivePending_
            || Tab->session_->Snapshot().lifecycle_ != DocumentLifecycle::Ready) return false;
        if (Tab->pane_->ViewId() == "pdf") return !Tab->serializationError_;
        if (Tab->pane_->ViewId() != "text") return false;
        QByteArray Unused;
        return Tab->pane_->CaptureTextRecovery(Unused, false).has_value();
    }

    void DocumentWorkspaceWidget::restoreViewerSession(const std::shared_ptr<Tab>& Tab)
    {
        Tab->loading_ = true;
        auto* Watcher = new QFutureWatcher<storage::Result<QJsonObject>>(this);
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Tab, Watcher] {
            auto Result = Watcher->result();
            Watcher->deleteLater();
            if (Tab->closed_) return;
            Tab->loading_ = false;
            if (!Result.HasValue()) {
                Tab->error_ = QString::fromStdString(Result.Failure().code_);
                Tab->pane_->ShowOpenError(hc::ui::DescribeDocumentScreen(Tab->error_, Tab->path_));
                update(); tryFinishClose(); return;
            }
            const auto Item = Result.Value();
            const auto Snapshot = Item["snapshot"].toString();
            if (Item["networkOriginal"].toBool()) Tab->viewer_.networkPath_ = Item["path"].toString();
            if (Snapshot.isEmpty() && Tab->viewer_.copyOnly_) {
                Tab->error_ = "document-session-unavailable";
                Tab->pane_->ShowOpenError(hc::ui::DescribeDocumentScreen(Tab->error_, Tab->path_));
                update(); tryFinishClose(); return;
            }
            Tab->viewer_.previous_ = Item["documentId"].toString();
            Tab->hotExitRestore_ = true;
            const auto Position = Item["position"].toObject();
            if (Item["kind"] == "pdf") {
                Tab->recoveryBaseline_ = Item["baselineSha256"].toString();
                Tab->restorePosition_ = Position;
            } else if (Snapshot.isEmpty()) {
                TextRecoveryState Text;
                Text.anchor_ = Position["anchor"].toInteger();
                Text.caret_ = Position["caret"].toInteger();
                Text.firstLine_ = Position["firstLine"].toInteger();
                Text.firstSubLine_ = Position["firstSubLine"].toInteger();
                Text.xOffset_ = Position["xOffset"].toInteger();
                Tab->cleanRestoreState_ = Text;
            }
            // 해시가 다른 경우 load가 이 경로에만 별도 사본을 만든다.
            if (!Snapshot.isEmpty()) {
                Tab->path_ = recoveryRoot_ + "/restored-" + QUuid::createUuid().toString(QUuid::Id128)
                    + (Item["kind"] == "pdf" ? ".pdf" : ".txt");
                load(Tab, false, recoveryRoot_ + "/" + Snapshot);
            } else load(Tab);
        });
        Watcher->setFuture(QtConcurrent::run([Store = recovery_, Id = Tab->viewer_.id_, Path = Tab->path_, Lock = Tab->viewer_.lock_] {
            return viewerRecovery::Read(*Store, Id, Path);
        }));
    }

    // 창 전체를 닫는 편집기와 달리, 한 탭이 끝나도 같은 뷰어가 다른 탭을 계속 보일 수 있다.
    void DocumentWorkspaceWidget::publishViewerSession(const std::shared_ptr<Tab>& Tab, bool Closing)
    {
        auto& Session = Tab->viewer_;
        RecoverySnapshot Capture;
        QJsonObject Item{{"documentId", Tab->id_}, {"path", Tab->path_}};
        if (!Session.networkPath_.isEmpty()) {
            Item["path"] = Session.networkPath_;
            Item["networkOriginal"] = true;
        }
        // 사본을 쓰느라 올리기 전의 편집 번호다. 보관을 청한 쪽이 버려도 된다고 답한 내용인지 견준다.
        std::uint64_t Edited = 0;
        if (Closing) {
            QGuiApplication::inputMethod()->commit();
            Edited = Tab->Revision();
            if (Tab->Dirty()) Tab->session_->AdvanceRecoveryRevision();
        }
        Capture.document_ = Tab->session_->Snapshot();
        Capture.viewId_ = Tab->pane_->ViewId().toStdString();
        if (Capture.viewId_ == "pdf") {
            Item["kind"] = "pdf";
            Item["baselineSha256"] = QString::fromLatin1(Tab->input_.hash_.toHex());
            Item["position"] = Tab->pane_->PdfPosition();
            if (Tab->Dirty()) Capture.bytes_ = Tab->session_->Text();
        } else {
            const auto Native = Tab->session_->NativeText();
            QByteArray Bytes;
            Capture.text_ = Tab->pane_->CaptureTextRecovery(Bytes, Tab->Dirty() && !Native);
            if (!Capture.text_) {
                if (Closing) viewerResult_ = Error("document-session-incomplete");
                return;
            }
            auto& Text = *Capture.text_;
            Text.baselineSha256_ = Tab->input_.hash_.toHex().toStdString();
            Item["position"] = QJsonObject{{"anchor", double(Text.anchor_)}, {"caret", double(Text.caret_)},
                {"firstLine", double(Text.firstLine_)}, {"firstSubLine", double(Text.firstSubLine_)}, {"xOffset", double(Text.xOffset_)}};
            if (Native) passRecoveryText(Tab, Capture);
            else Capture.bytes_ = Bytes.toStdString();
        }
        Session.parking_ = Closing;
        if (Closing) Tab->pane_->setEnabled(false);
        Tab->checkpointing_ = true;
        const auto Revision = Tab->Revision();
        const auto Generation = Capture.document_.generation_;
        auto* Watcher = new QFutureWatcher<storage::Result<RecoverySnapshot>>(this);
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Tab, Watcher, Closing, Revision, Generation, Edited, Dirty = Capture.document_.dirty_] {
            auto Result = Watcher->result();
            Watcher->deleteLater();
            Tab->checkpointing_ = false;
            auto& Session = Tab->viewer_;
            Session.parking_ = false;
            Tab->recordRetry_.Record(Result.HasValue());
            const bool Current = Revision == Tab->Revision() && Generation == Tab->session_->Snapshot().generation_;
            if (Result.HasValue()) {
                Session.published_ = true;
                Session.previous_.clear();
                if (Current) Tab->checkpointedRevision_ = Revision;
            } else if (Current && Tab->Dirty()) {
                // 사본만 쓰고 세션 교체에 실패했을 수 있으므로 다음 쓰기는 새 버전으로 한다.
                Tab->session_->AdvanceRecoveryRevision();
            }
            if (Closing) {
                if (!Result.HasValue()) viewerResult_ = Error(QString::fromStdString(Result.Failure().code_));
                else if (!Current || (Tab->Dirty() && !Tab->session_->AuthorizeRecoveryClose(Result.Value())))
                    viewerResult_ = Error("document-session-changed");
                else {
                    retire(Tab, false, true);
                    if (Tab->closed_) {
                        viewerResult_ = {{"parked", true}, {"sessionId", Session.id_}, {"dirty", Dirty}, {"revision", QString::number(Edited)}};
                        Session.lock_.reset();
                    } else viewerResult_ = Error("document-session-close");
                }
                if (!Tab->closed_) Tab->pane_->setEnabled(true);
            } else if (Tab->closed_ || (!Tab->Dirty() && !Current)) {
                cleanupRecovery(Tab, Tab->closed_ ? Tab->Revision() : Tab->session_->Snapshot().savedRevision_);
            }
            update(); tryFinishClose();
        });
        Watcher->setFuture(QtConcurrent::run([Store = recovery_, Id = Session.id_, Previous = Session.previous_, Lock = Session.lock_,
            Item, Closing, Capture = std::move(Capture)]() mutable {
            return viewerRecovery::Publish(*Store, Id, Item, std::move(Capture), Closing, Previous);
        }));
    }

    QJsonObject DocumentWorkspaceWidget::viewerSessionCommand(const QJsonObject& Request)
    {
        if (!viewerSessions_) return Error("document-session-unsupported");
        const auto Action = Request["action"].toString();
        if (Action == "sessionResult") return viewerResult_.isEmpty() ? Error("document-session-missing") : viewerResult_;
        if (viewerResult_["pending"].toBool()) return Error("document-session-busy");
        auto Id = Request["sessionId"].toString();
        if (Id.isEmpty() && Action == "park") {
            const auto Target = Request.contains("documentId") ? find(Request["documentId"].toString()) : active();
            if (Target) Id = Target->viewer_.id_;
        }
        if (recovery_->SessionLockPath(Id).isEmpty()) return Error("document-hotexit-session-id");
        if (Action == "park") {
            for (const auto& Tab : documents_) if (Tab->viewer_.id_ == Id) {
                if (Request.contains("documentId") && Request["documentId"] != Tab->id_) return Error("document-stale-id");
                if (Request.contains("generation") && Request["generation"] != QString::number(Tab->session_->Snapshot().generation_))
                    return Error("document-stale-generation");
                if (Request["ifClean"].toBool()) {
                    // 숨은 탭을 정리하기로 결정한 뒤 편집이 들어왔으면 화면을 유지한다.
                    if (Tab->Dirty() || Tab->archivePending_) return Error("document-session-changed");
                }
                if (Tab->checkpointing_) return Error("document-session-checkpoint");
                if (!viewerParkable(Tab)) return Error("document-session-unavailable");
                if (!Tab->CloseError(true).isEmpty() || Tab->pane_->IsBusy() || Tab->closeRequested_ || closingWorkspace_)
                    return Error("document-session-busy");
                viewerResult_ = {{"pending", true}, {"sessionId", Id}};
                publishViewerSession(Tab, true);
                return viewerResult_;
            }
            return Error("document-session-missing");
        }
        viewerResult_ = {{"pending", true}, {"sessionId", Id}};
        auto* Watcher = new QFutureWatcher<storage::Result<storage::Unit>>(this);
        ++recoveryWorkers_;
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Id] {
            auto Result = Watcher->result();
            Watcher->deleteLater(); --recoveryWorkers_;
            viewerResult_ = Result.HasValue() ? QJsonObject{{"discarded", true}, {"sessionId", Id}}
                : Error(QString::fromStdString(Result.Failure().code_));
            update(); tryFinishClose();
        });
        Watcher->setFuture(QtConcurrent::run([Store = recovery_, Id, OnlyClean = Action == "closeCleanSession"] {
            return viewerRecovery::Discard(*Store, Id, OnlyClean);
        }));
        return viewerResult_;
    }
    void DocumentWorkspaceWidget::Checkpoint()
    {
        hc::startup::Span InputTrace("input.recovery.checkpoint");
        if (hotExitClosing_ || hotExitPublishing_) return;
        if (sessionPublishing() && IsIdle()) publishHotExitSession(false);
        if (!pendingHostOpen_.isEmpty()) for (const auto& Tab : documents_) if (Tab->hostSlot_) {
            if (Tab->loading_ || Tab->navigating_ || Tab->saving_ || !Tab->pendingToken_.isEmpty() || Tab->checkpointing_ || Tab->pane_->IsBusy()) break;
            if (!Tab->Dirty() || Tab->checkpointedRevision_ == Tab->Revision()) {
                const auto Next = std::exchange(pendingHostOpen_, {});
                retire(Tab, true, true); open(Next["path"].toString(), true, Next["sourceToken"].toString(), Next["broker"].toBool(), {}, Next["displayName"].toString(), Next["readPrefix"].toObject()); return;
            }
        }
        // A host-slot replacement must preserve dirty content even when periodic recovery is disabled.
        if (pendingHostOpen_.isEmpty() && std::ranges::none_of(documents_, [](const auto& Item) { return Item->remote_ && Item->Dirty(); }) && !appliedPreferences_["documentViews"].toObject()["textView"].toObject()["recoveryEnabled"].toBool(hc::defaults::edit::ViewValue("textView/recoveryEnabled").toBool())) return;
        for (const auto& Tab : documents_) {
            // EPUB source drafts are tokens, not a recovery archive. Never persist them as EPUB bytes.
            if(Tab->pane_->IsEpub()){Tab->pane_->CheckpointEpub();continue;}
            if (viewerParkable(Tab) && pendingHostOpen_.isEmpty()) {
                if (!Tab->checkpointing_ && !Tab->saving_ && Tab->pendingToken_.isEmpty() && Tab->recordRetry_.Due()
                    && (!Tab->viewer_.published_ || Tab->checkpointedRevision_ != Tab->Revision()))
                    publishViewerSession(Tab, false);
                continue;
            }
            if (Tab->Dirty() && !Tab->loading_) completeRecoveryText(Tab);
            if (Tab->loading_ || Tab->navigating_ || Tab->closed_ || Tab->checkpointing_ || !Tab->Dirty() || Tab->checkpointedRevision_ == Tab->Revision()) continue;
            // A replacement of the host slot waits for this record, so it does not wait for the next retry.
            if (!Tab->recordRetry_.Due() && !(Tab->hostSlot_ && !pendingHostOpen_.isEmpty())) continue;
            const auto Native = Tab->session_->NativeText();
            auto Bytes = Native ? std::string{} : Tab->pane_->ViewId() == "image" ? Tab->pane_->Content().toStdString() : Tab->session_->Text();
            if (!hosted_ && !Native && Tab->pane_->ViewId() != "pdf" && Bytes.size() > DocumentByteLimit) { Tab->error_ = "document-recovery-budget"; continue; }
            RecoverySnapshot Record; Record.document_ = Tab->session_->Snapshot(); Record.bytes_ = std::move(Bytes);Record.viewId_=Tab->pane_->ViewId().toStdString();
            if (hotExitEligible(Tab)) {
                QByteArray Utf8; Record.text_ = Tab->pane_->CaptureTextRecovery(Utf8, !Native);
                if (Record.text_) {
                    Record.viewId_ = "text"; Record.bytes_ = Utf8.toStdString(); Record.ownerWindow_ = workspaceId_.toStdString();
                    Record.text_->untitled_ = !Tab->temporarySource_.isEmpty(); Record.text_->untitledNumber_ = Tab->untitledNumber_;
                    Record.text_->baselineSha256_ = Record.text_->untitled_ ? std::string{} : Tab->input_.hash_.toHex().toStdString();
                    if (Record.text_->untitled_) Record.document_.source_.localPath_.clear();
                }
            }
            if (Native) passRecoveryText(Tab, Record);
            const auto Revision = Tab->Revision(); Tab->checkpointing_ = true;
            auto* Watcher = new QFutureWatcher<storage::Result<RecoverySnapshot>>(this);
            connect(Watcher, &QFutureWatcherBase::finished, this, [this, Tab, Watcher, Revision, SavedRevision = Record.document_.savedRevision_, SourcePath = Tab->session_->Snapshot().source_.localPath_] {
                const bool Stored = Watcher->result().HasValue();
                if (Stored) Tab->checkpointReceipt_ = Watcher->result().Value();
                Watcher->deleteLater(); Tab->checkpointing_ = false;
                const bool CurrentBaseline=SavedRevision==Tab->session_->Snapshot().savedRevision_ && SourcePath==Tab->session_->Snapshot().source_.localPath_;
                // A completed save retires older checkpoints. A store rejected by
                // that retirement is not a failure of the current dirty revision.
                if (Stored || CurrentBaseline) Tab->recordRetry_.Record(Stored);
                if (Stored || !CurrentBaseline) Tab->checkpointedRevision_ = Stored && CurrentBaseline
                    ? Revision : std::numeric_limits<std::uint64_t>::max();
                if (Stored && Tab->reconnect_ && CurrentBaseline && Revision == Tab->Revision())
                    if (auto *Note = Tab->reconnect_->findChild<QLabel*>("remoteRecoveryStatus"))
                        Note->setText(tr("연결되면 자동으로 저장합니다. 그동안 계속 편집할 수 있습니다. 편집한 내용은 이 PC의 복구 파일에도 보관했습니다."));
                // The record is on disk; now it gets a base file, so that it survives changes to the original.
                if (Stored && !Tab->closed_ && Tab->Dirty()) completeRecoveryText(Tab);
                if (Tab->hostSlot_ && !pendingHostOpen_.isEmpty()) {
                    if (Stored && !Tab->closed_) Checkpoint();
                    else { pendingHostOpen_ = {}; if (Tab->pane_) Tab->pane_->SetReadOnly(false); }
                }
                else if (!Tab->Dirty()) cleanupRecovery(Tab, Tab->session_->Snapshot().savedRevision_);
                update(); tryFinishClose();
            });
            auto Recovery = recovery_; Watcher->setFuture(QtConcurrent::run([Recovery, Record = std::move(Record)]() mutable {
                return Recovery->Store(std::move(Record));
            }));
        }
    }
    void DocumentWorkspaceWidget::passRecoveryText(const std::shared_ptr<Tab>& Tab, RecoverySnapshot& Record) const
    {
        Record.native_ = Tab->session_->NativeText();
        Record.nativeEncoding_ = Tab->pane_->SaveEncoding().toStdString(); Record.nativeBom_ = Tab->pane_->SaveBom();
        Record.original_ = Tab->recoveryOriginal_; Record.textState_ = Tab->recoveryText_;
    }
    QJsonObject DocumentWorkspaceWidget::Snapshot() const
    {
        PROCESS_MEMORY_COUNTERS_EX Memory{}; Memory.cb = sizeof(Memory);
        K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&Memory), sizeof(Memory));
        QJsonArray Tabs, Pending;
        for (const auto& Tab : documents_) {
            auto State = Tab->session_->Snapshot(); auto Capability = Tab->session_->Capabilities();
            auto InputHash = QString::fromLatin1(Tab->input_.hash_.toHex());
            auto View = Tab->pane_->ViewState();
            if (property("hc.compactPreview").toBool()) {
                QJsonArray Visible;
                for (auto* Widget : findChildren<QWidget*>()) {
                    if (!Widget->isVisible()) continue;
                    const auto Name = Widget->objectName();
                    if (Widget == menu_ || Widget == statusSlot_->parentWidget() || qobject_cast<QToolBar*>(Widget)
                        || Name == "fmDockAreaTitleBar" || Name.startsWith("fmDockSideBar")
                        || Name == "fmDockAutoHideFlyout" || Name == "documentSearchHost")
                        Visible.append(Name.isEmpty() ? QString::fromLatin1(Widget->metaObject()->className()) : Name);
                }
                View["visibleChrome"] = Visible;
                if (panelBar_) {
                    if (Tab->pane_->HasBook()) View["bookBytes"] = qint64(Tab->input_.source_.size_);
                    else View["panelControls"] = panelBar_->Controls();
                    View["checkpointCurrent"] = Tab->viewer_.published_ && Tab->checkpointedRevision_ == Tab->Revision();
                    if (panelKeySerial_) View["panelKey"] = QJsonObject{{"serial", panelKeySerial_}, {"step", panelKeyStep_}};
                    if (!panelExitToken_.isEmpty() && !closingWorkspace_ && !viewerCloseRequested_)
                        View["exitCancelled"] = panelExitToken_;
                    View["outlineOpen"] = tools_.value("outline") && !tools_.value("outline")->isClosed();
                } else Capability.save_ = Capability.saveAs_ = false;
            }
            if (Tab->input_.sheet_ || Tab->input_.prefixTotal_ >= 0) Capability.save_ = Capability.saveAs_ = false;
            const bool MarkdownPending = State.lifecycle_ == DocumentLifecycle::Ready
                && View["markdown"].toObject()["pending"].toBool();
            if (MarkdownPending)
                State.lifecycle_ = DocumentLifecycle::Opening;
            if(Tab->pane_->IsProcessDocument()){
                if (Tab->pane_->UsesDocumentWebHelper()) InputHash = View["inputSha256"].toString();
                Capability.save_=Tab->originalSave_ && Tab->pane_->CanEditEpub();Capability.saveAs_=Tab->pane_->CanEditEpub();
                if(!View["error"].toString().isEmpty())State.error_=storage::Error{storage::ErrorCategory::Unavailable,View["error"].toString().toStdString()};
                if(State.error_)State.lifecycle_=DocumentLifecycle::Failed;
                else if(!View["ready"].toBool())State.lifecycle_=DocumentLifecycle::Opening;
            }
            const auto Code = !Tab->error_.isEmpty() ? Tab->error_ : State.error_ ? QString::fromStdString(State.error_->code_) : !State.cleanupErrors_.empty() ? QString("document-saved-cleanup-warning") : QString{};
            QJsonArray Cleanup; for (const auto& Issue : State.cleanupErrors_) Cleanup.append(QString::fromStdString(Issue.code_));
            Tabs.append(QJsonObject{{"documentId", Tab->id_}, {"path", Tab->path_},
                {"sessionId", Tab->viewer_.id_}, {"parkable", viewerParkable(Tab)}, {"recoveryNotice", Tab->recoveryNotice_},
                {"networkOriginal", Tab->viewer_.networkPath_}, {"originalComparison", Tab->viewer_.comparison_},
                {"displayName", documentName(*Tab)}, {"inputSha256", InputHash},
                {"sourceReady", (Tab->pane_->IsEpub() || MarkdownPending) && !Tab->loading_ && !Tab->closeRequested_ && !closingWorkspace_ && !Tab->input_.hash_.isEmpty() && Tab->error_.isEmpty()},
                {"textPresentationReady", Tab->loading_ && !Tab->closeRequested_ && Tab->pane_->HasTextLoadingPreview()},
                {"imagePresentationReady", !Tab->closeRequested_ && !closingWorkspace_ && Code.isEmpty()
                    && (Tab->loading_ || Tab->navigating_ ? Tab->pane_->HasLoadingPreview() : Tab->pane_->ImagePresentationReady())},
                {"archivePending", Tab->archivePending_}, {"archiveUpdating", Tab->archiveUpdating_}, {"archiveDiscard", Tab->archiveDiscard_}, {"dirty", State.dirty_}, {"loading", Tab->loading_ || Tab->navigating_ || MarkdownPending || (Tab->pane_->IsProcessDocument()&&State.lifecycle_==DocumentLifecycle::Opening)},
                {"checkpointing", Tab->checkpointing_}, {"saving", Tab->saving_ || !Tab->pendingToken_.isEmpty()}, {"saveQueued", bool(Tab->queuedSave_)}, {"revision", QString::number(State.revision_)},
                {"savedRevision", QString::number(State.savedRevision_)}, {"generation", QString::number(State.generation_)}, {"recoveryOff", Tab->RecoveryOff()},
                {"lifecycle", Life(State.lifecycle_)}, {"saveState", SaveState(State.saveState_)}, {"error", Code},
                {"errorCategory", State.error_ ? int(State.error_->category_) : -1}, {"cleanupWarnings", Cleanup},
                {"archiveImageStep", Tab->archiveImageStep_}, {"archiveNavigationToken", Tab->archiveNavigationToken_}, {"navigationSourceToken", Tab->navigationSourceToken_},
                {"preparation",Tab->preparation_}, {"sourceToken", Tab->sourceToken_}, {"canSave", Capability.save_}, {"canSaveAs", Capability.saveAs_}, {"hostSlot", Tab->hostSlot_}, {"view",View}});
            if (!Tab->pendingToken_.isEmpty()) Pending.append(QJsonObject{{"documentId", Tab->id_}, {"sourceToken", Tab->sourceToken_},
                {"saveToken", Tab->pendingToken_}, {"generation", QString::number(Tab->pending_->generation_)},
                {"revision", QString::number(Tab->pending_->revision_)}, {"byteLength", QString::number(Tab->pendingSize())},
                {"sha256", QString::fromLatin1(Tab->pendingHash_)}});
        }
        const auto Active = active();
        return {{"protocolVersion", int(HostVersion)}, {"workspaceId", workspaceId_}, {"documents", Tabs}, {"pendingSaves", Pending},
            {"clipboard", clipboardRequest_}, {"editRequest",editRequest_}, {"recoveryList", recoveryList_}, {"activeDocumentId", Active ? Active->id_ : QString{}}, {"idle", IsIdle()},
            {"sessionId", Active ? Active->viewer_.id_ : QString{}}, {"parkable", viewerParkable(Active)}, {"sessionResult", viewerResult_},
            {"loadingImage", Active && Active->loading_ && !Active->closeRequested_ ? Active->loadingImage_ : QJsonObject{}},
            {"memoryPrivateBytes", QString::number(Memory.PrivateUsage)}, {"memoryPeakWorkingSetBytes", QString::number(Memory.PeakWorkingSetSize)}, {"memoryPeakPrivateBytes", QString::number(Memory.PeakPagefileUsage)},
            {"hotExitClosing", hotExitClosing_}, {"hotExitEnabled", hotExitEnabled()}, {"shellError", shellError_}, {"recoveryRoot", recoveryRoot_}, {"dpr", devicePixelRatioF()}, {"tabbed", tabbed_}, {"chrome", chrome_->Settings()},
            {"closeViewerOnEscape", closeViewerOnEscape_}, {"closeRequested", viewerCloseRequested_}, {"workspaceRoot", workspaceRoot_},
            {"hostRequest", hostRequest_}, {"hostFullscreen", hostFullscreen_}, {"hostKeys", hostKeys()}};
    }
    QJsonObject DocumentWorkspaceWidget::HandleMessage(const QJsonObject& Envelope)
    {
        const auto Type = Envelope["messageType"].toString();
        const auto Payload = Envelope["payload"].toObject();
        bool Valid = false; const auto Id = Envelope["requestId"].toString().toULongLong(&Valid);
        auto Reply = [&](const QJsonObject& Result, const QString& ReplyType = {}) {
            const auto Body = Result.contains("error") ? QJsonObject{{"code", Result["error"]}, {"category", Result["errorCategory"]}} : Result;
            return QJsonObject{{"protocolVersion", int(HostVersion)}, {"requestId", Envelope["requestId"]}, {"workspaceId", workspaceId_},
                {"documentId", Envelope["documentId"]}, {"generation", Envelope["generation"]},
                {"messageType", Result.contains("error") ? QString("Error") : ReplyType.isEmpty() ? Type + "Result" : ReplyType},
                {"payloadLength", QJsonDocument(Body).toJson(QJsonDocument::Compact).size()}, {"payload", Body}};
        };
        if (Envelope["protocolVersion"].toInt(-1) != HostVersion) return Reply(Error("document-protocol-version"));
        if (!Valid || Id <= lastMessage_ || !Envelope["payload"].isObject()
            || Envelope["payloadLength"].toInteger(-1) != QJsonDocument(Payload).toJson(QJsonDocument::Compact).size())
            return Reply(Error("document-envelope-fields"));
        if (Type != "Hello" && (!negotiated_ || Envelope["workspaceId"].toString() != workspaceId_)) return Reply(Error("document-workspace-token"));
        lastMessage_ = Id;
        if (Type == "Hello") {
            if (negotiated_) return Reply(Error("document-hello-repeated"));
            // Negotiating the existing broker channel keeps clipboard commands
            // on the parent side even when RHWP needs an unrestricted native UI.
            SetClipboardBroker(true);
            viewerSessions_ = hosted_ && Payload["capabilities"].toArray().contains("viewerSessions");
            QJsonArray Capabilities{"mixedTabs", "saveStream", "clipboardBroker", "recovery"};
            if (viewerSessions_) {
                Capabilities.append("viewerSessions");
                if (Payload["capabilities"].toArray().contains("networkSessions")) Capabilities.append("networkSessions");
            }
            negotiated_ = true; return Reply({{"capabilities", Capabilities},
                {"maxDocumentBytes", hosted_?0:int(DocumentByteLimit)}, {"maxChunkBytes", int(HostChunkLimit)}, {"maxTabs", hosted_?0:16},
                {"imageExtensions", QJsonArray::fromStringList(ImageExtensions())}}, "Ready");
        }
        if (Type == "Heartbeat") return Reply({{"alive", true}, {"idle", IsIdle()}});
        if (Type == "OpenDocuments") {
            const auto Inputs = Payload["documents"].toArray(); const bool Replace = Payload["replace"].toBool();
            if ((Inputs.isEmpty() && !Replace) || (!hosted_ && Inputs.size() > 16)) return Reply(Error("document-open-count"));
            for (const auto& Input : Inputs) {
                const auto Name = Input.toObject().value("displayName");
                if (!Name.isUndefined() && (!Name.isString() || Name.toString().size() > 1024
                    || Name.toString().contains(QChar::Null) || Name.toString().contains('/')
                    || Name.toString().contains('\\') || Name.toString().contains('\r') || Name.toString().contains('\n')))
                    return Reply(Error("document-display-name"));
            }
            // A preview shows one document: the opened ones take the place of these.
            const auto Previous = Replace ? documents_ : decltype(documents_){};
            for (const auto& Tab : Previous)
                if (const auto Reason = Tab->CloseError(); !Reason.isEmpty()) return Reply(Error(Reason));
            // Commander recycles a closed viewer as its next warm viewer.
            viewerCloseRequested_ = false;
            QJsonArray Results; for (const auto& Input : Inputs) {
                const auto Item = Input.toObject();
                bool Bound = false;
                const auto SessionId = Item["sessionId"].toString();
                const bool Local = Item["localOriginal"].toBool() && !Item["copyOnly"].toBool() && !Item["archiveFolder"].toBool()
                    && Item["readingSource"].toObject()["entry"].toString().isEmpty();
                if(SessionId.isEmpty() && Item["bindExistingHost"].toBool() && Item["hostSlot"].toBool() && Item["sourceToken"].toString().size()==32) {
                    for(const auto& Tab:documents_) if(Tab->hostSlot_ && Tab->sourceToken_.isEmpty() && !Tab->loading_ && !Tab->saving_
                        && !Tab->closeRequested_ && !closingWorkspace_ && !Tab->Dirty()
                        && (!Tab->pane_->IsBusy() || Tab->pane_->IsEpub() || (Tab->pane_->ImagePresentationReady() && !Tab->pane_->IsEditing()))
                        && Tab->session_->Snapshot().lifecycle_==DocumentLifecycle::Ready
                        && (Tab->remote_ ? Tab->path_ == Item["path"].toString() :
                            QFileInfo(Tab->path_).absoluteFilePath().compare(QFileInfo(Item["path"].toString()).absoluteFilePath(),Qt::CaseInsensitive)==0)
                        && ((Item["readOnlyBook"].toBool() && Tab->input_.book_ && !Item["broker"].toBool())
                            || QString::fromLatin1(Tab->input_.hash_.toHex())==Item["sha256"].toString())) {
                        // The SDK already decoded this exact snapshot. Transfer its
                        // original-provider binding without decoding/creating a second view.
                        const auto Begun=Tab->session_->BeginOpen(true);
                        if(!Begun.HasValue())break;
                        Tab->sourceToken_ = Item["sourceToken"].toString();
                        const bool CompositeOnly = Tab->input_.sheet_ || Tab->input_.partialImage_ || (Tab->input_.viewId_ == "image" && IsCompositeOnlyImage(Tab->input_.bytes_));
                        Tab->broker_ = Item["broker"].toBool() && !Tab->input_.book_ && !Tab->pane_->IsProcessDocument() && !CompositeOnly;
                        Tab->displayName_=Item["displayName"].toString();
                        SourceIdentity Source{Tab->input_.source_,{},Tab->path_.toUtf8().toStdString(),Tab->sourceToken_.toStdString(),Tab->broker_};
                        {auto Serialized=Tab->pane_->SerializeSession();Tab->serializationError_=Serialized.error_;Tab->session_->CompleteOpen(Begun.Value(),OpenedDocument{std::move(Source),Serialized.bytes_.toStdString()});}
                        if (Tab->pane_->ViewId() == "text") Tab->session_->AdoptTextSnapshot(Tab->pane_->CaptureTextSnapshot());
                        QJsonObject Result{{"documentId", Tab->id_}, {"boundExistingHost", true}};
                        if (Local && viewerSessions_ && hotExitEnabled() && !Tab->remote_
                            && (Tab->pane_->ViewId() == "text" || Tab->pane_->ViewId() == "pdf")) {
                            const auto Id = QUuid::createUuid().toString(QUuid::Id128);
                            Tab->viewer_.lock_ = viewerRecovery::Acquire(*recovery_, Id);
                            if (Tab->viewer_.lock_) {
                                Result["sessionId"] = Tab->viewer_.id_ = Id;
                                if (Item["networkOriginal"].toBool()) Tab->viewer_.networkPath_ = Item["path"].toString();
                            }
                        }
                        Results.append(Result);
                        update();Bound=true;break;
                    }
                }
                if (!Bound) {
                    auto Prefix = Item["readPrefix"].toObject();
                    Prefix["networkOriginal"] = Item["networkOriginal"].toBool();
                    Prefix["networkCopyOnly"] = Item["networkCopyOnly"].toBool();
                    Results.append(open(Item["path"].toString(), Item["hostSlot"].toBool(), Item["sourceToken"].toString(),
                        Item["broker"].toBool(), {}, Item["displayName"].toString(), Prefix, UntitledKind::None, Local, SessionId));
                }
                const auto Origin=Item["readingSource"].toObject();
                const bool Archive = Item["archiveFolder"].toBool();
                if (Archive || QFileInfo(Origin["path"].toString()).isAbsolute()) for (const auto& Tab : documents_) if (Tab->sourceToken_ == Item["sourceToken"].toString() && !Tab->sourceToken_.isEmpty()) {
                    if (Archive) Tab->archiveNavigationToken_ = Tab->sourceToken_;
                    Tab->readingPath_ = Origin["path"].toString();
                    Tab->readingEntry_ = Origin["entry"].toString().replace('\\', '/');
                    Tab->pane_->SetReadingSource(Tab->readingPath_, Tab->readingEntry_, Archive);
                }
            }
            // Closed after the next one took the place, so its area is neither removed and built again nor painted
            // empty in between. Loading documents are cancelled.
            for (const auto& Tab : Previous) {
                const bool Kept = std::any_of(Results.begin(), Results.end(), [&](const auto& Item) { return Item.toObject()["documentId"] == Tab->id_; });
                if (!Kept && !Tab->closed_) retire(Tab, false);
            }
            if (Replace) update();
            return Reply({{"documents", Results}});
        }
        static const QMap<QString, QString> Actions{{"DocumentState", "state"}, {"ActivateDocument", "activate"}, {"SaveRequest", "prepareSave"},
            {"SaveRead", "saveRead"}, {"SaveResult", "commitSave"}, {"ClipboardResult", "clipboardResult"},
            {"PrepareClose", "prepareClose"}, {"CloseDecision", "close"}, {"Cancel", "cancel"}, {"Execute", ""}};
        if (!Actions.contains(Type)) return Reply(Error("document-message-type"));
        auto Request = Payload;
        if (Type != "Execute") Request["action"] = Actions[Type];
        if (!Envelope["documentId"].toString().isEmpty()) {
            Request["documentId"] = Envelope["documentId"]; Request["generation"] = Envelope["generation"];
        }
        return Reply(Handle(Request), Type == "DocumentState" ? "DocumentStateChanged" : QString{});
    }
    QJsonObject DocumentWorkspaceWidget::Handle(const QJsonObject& Request)
    {
        const auto Action = Request["action"].toString();
        if (Request.contains("protocolVersion") && Request["protocolVersion"].toInt() != HostVersion) return Error("document-protocol-version");
        if (Action == "setDocumentAppearance") return epubui::ApplyAppearance(Request["appearance"].toObject(), !hosted_)
            ? QJsonObject{{"accepted", true}} : Error("document-appearance-invalid");
        if (Action == "state") return Snapshot();
        if (Action == "park" || Action == "discardSession" || Action == "closeCleanSession" || Action == "sessionResult") return viewerSessionCommand(Request);
        if (Action == "hostFullscreen") {
            if (!inHostPreview()) return Error("document-not-hosted");
            setHostFullscreen(Request["active"].toBool(), Request["key"].toString());
            return {{"accepted", true}};
        }
        if (Action == "hostKey") {
            const auto Tab = active();
            if (!Tab || (Tab->pane_->HasBook() && Request.contains("documentId") && Request["documentId"] != Tab->id_))
                return Error("document-host-key");
            const auto Id = Request["id"].toString();
            for (const auto& Item : hostKeys()) if (Item.toObject()["id"] == Id) {
                if (Tab->pane_->HasBook() && (Id == "image.volumeNext" || Id == "image.volumePrevious")) Tab->pane_->RunViewCommand(Id);
                else if (auto* Command = shortcutRouter_->Find(Id); Command && Command->isEnabled()) Command->trigger();
                return {{"accepted", true}};
            }
            return Error("document-host-key");
        }
        if (Action == "clearPreview") {
            if (!hosted_ || !property("hc.quickPreview").toBool() || !IsIdle()) return Error("preview-cache-busy");
            setHostFullscreen(false, {});
            for (const auto& Tab : documents_) if (Tab->Dirty() || Tab->archivePending_ || Tab->archiveUpdating_) return Error("preview-cache-dirty");
            const auto Tabs = documents_;
            for (const auto& Tab : Tabs) retire(Tab, false);
            update();
            return documents_.empty() ? QJsonObject{{"accepted", true}} : Error("preview-cache-busy");
        }
        if (Action == "requestViewerClose") {
            if (!hosted_) return Error("document-not-hosted");
            QTimer::singleShot(0, this, [this, Token = Request["exitToken"].toString().left(32)] {
                RequestViewerClose();
                if (panelBar_) { panelExitToken_ = Token; emit StateChanged(); }
            });
            return {{"accepted", true}};
        }
        if (Action == "present" || Action == "conceal") return {{"accepted", hosted_}};
        if (Action == "escape") {
            if (auto Tab = active(); Tab && Tab->pane_->HasBook()) {
                if (Request.contains("documentId") && Request["documentId"] != Tab->id_) return Error("document-host-key");
                if (Tab->pane_->Execute(Request)["accepted"].toBool()) return {{"accepted", true}};
            }
            escapeViewer();
            return {{"accepted", hosted_ && closeViewerOnEscape_}};
        }
        if (Action == "preferences") { findChild<QAction*>("documentPreferences")->trigger(); return {{"accepted", true}}; }
        // Automation keeps "new" = a text document; "kind" picks markdown · image · epub without the popup.
        if (Action == "new") return newDocument(NewDocumentKindFrom(Request["kind"].toString()));
        if (Action == "epub.recovery.open") return openEpubRecovery(Request["path"].toString());
        if (Action == "focus") {
            if (hosted_ && !IsWindowVisible(reinterpret_cast<HWND>(winId()))) return {{"accepted", false}};
            // A background/prepared helper must not activate either its Qt
            // shell or HC over another foreground application or command window.
            const auto NativeWindow = reinterpret_cast<HWND>(winId());
            const auto Foreground = GetForegroundWindow();
            // Showing a reparented Qt shell can briefly make that child the
            // foreground window. Permit repairing our own shell's activation,
            // but never steal focus from another application or a settings dialog.
            // The host's own foreground can also be one of its child windows (HyperCommander's file list).
            if (hosted_ && GetAncestor(Foreground, GA_ROOT) != GetAncestor(NativeWindow, GA_ROOT)) return {{"accepted", false}};
            if(auto Tab=active();Tab&&!Tab->loading_){
                if(!QApplication::activePopupWidget()&&!QApplication::activeModalWidget()){
                    QApplication::setActiveWindow(this);setFocusProxy(Tab->pane_->InputWidget());
                    const auto Native=reinterpret_cast<HWND>(winId());
                    // Qt tracks this workspace as its active shell, while Win32
                    // must keep the containing HC window active for keyboard input.
                    if(hosted_)SetActiveWindow(GetAncestor(Native,GA_ROOT));
                    // The native focus stays on this window and Qt hands the keys to the view's input. Never on the
                    // input's own HWND: a Markdown/reST preview or EPUB reader of another process then takes the
                    // keyboard from that container, and Qt counts it as gone from the application (no active
                    // window). A later switch to the source then has no focus to move, and keys stay in the
                    // hidden preview.
                    SetFocus(Native);
                    if (auto* Clicked = clickedInput()) Clicked->setFocus(Qt::MouseFocusReason);
                    else Tab->pane_->Focus();
                }
            }
            return {{"accepted",true}};
        }
        if (Action == "prepareViewer") {
            if (!hosted_ || !documents_.empty()) return Error("viewer-prepare-not-empty");
            PrepareDocumentTextRuntime(this);
            viewerCloseRequested_ = false;
            return {{"accepted", true}};
        }
        // The host is still taking a book out of another archive. Its first page can be shown already.
        if (Action == "frontImage") {
            if (!hosted_) return Error("viewer-front-image");
            const auto Image = ReadFrontImage(Request["path"].toString(), QSize(FrontImageExtent, FrontImageExtent));
            return {{"accepted", !Image.isNull()}, {"image", Image.isNull() ? QJsonObject{} : EncodeLoadingImageFrame(Image, FrontImageExtent)}};
        }
        if (Action == "open" || Action == "openHost") {
            // 넘겨받은 미리 보기 창은 보통 모습에서 시작한다. 전체 화면이면 파일 관리자가 다시 알린다.
            if (Action == "openHost") setHostFullscreen(false, {});
            const bool Local = Action == "open" && Request["localOriginal"].toBool(Request["sourceToken"].toString().isEmpty() && !Request["broker"].toBool()) && !Request["copyOnly"].toBool();
            const auto Reply = open(Request["path"].toString(), Action == "openHost", Request["sourceToken"].toString(), Request["broker"].toBool(),
                {}, Request["displayName"].toString(), Request["readPrefix"].toObject(), UntitledKind::None, Local, Request["sessionId"].toString());
            if(!hosted_ && Request["copyOnly"].toBool())if(auto Tab=find(Reply["documentId"].toString())){Tab->originalAuthority_=false;Tab->originalSave_=false;Tab->temporary_=true;}
            // 사용자가 연 파일(명령줄 · 두 번째 프로세스): 위 폴더의 워크스페이스를 찾는다(설계 6.3).
            if(!hosted_ && Action=="open" && !Reply.contains("error") && !Reply["duplicate"].toBool() && Request.contains("ancestors"))
                considerAncestors(Request["path"].toString(), Request["ancestors"].toString());
            return Reply;
        }
        if (Action == "chrome") { if (!ApplyChromeSettings(Request["settings"].toObject())) return Error("document-chrome-settings"); emit ChromeSettingsChanged(chrome_->Settings()); return {{"accepted", true}}; }
        if (Action == "cancelHost") { for (const auto& Tab : documents_) if (Tab->hostSlot_) { Tab->session_->Cancel(); Tab->cancellation_->request_stop();if (Tab->largeTextPrompt_) QMetaObject::invokeMethod(Tab->largeTextPrompt_.data(), &QDialog::reject, Qt::QueuedConnection);Tab->queuedSave_.reset();Tab->composingSave_=false;Tab->pane_->Cancel(); } return {{"accepted", true}}; }
        if (hotExitClosing_ && Action == "cancel") { cancelHotExitClose(); return {{"accepted", true}}; }
        if (hotExitClosing_ && Action != "snapshot" && Action != "prepareClose") return Error("document-hotexit-closing");
        if (Action == "checkpoint") { Checkpoint(); return {{"accepted", true}}; }
        if(Action=="editResult"){
            if(editRequest_.isEmpty()||Request["token"]!=editRequest_["token"])return Error("document-edit-token");
            if(auto Target=find(editRequest_["documentId"].toString());Target&&!Request["accepted"].toBool())Target->error_="document-editor-start-failed";
            else if((editRequest_["format"]=="epub-new" || editRequest_["format"]=="hwpx-new" || editRequest_["format"]=="explorer")&&!Request["accepted"].toBool())ShowShellError(tr("HyperEditor를 시작하지 못했습니다."));
            editRequest_={};update();return {{"accepted",true}};
        }
        if (Action == "prepareClose") {
            // 임시 파일에 저장한 뒤에도 압축 원본에 반영할지는 닫을 때 사용자가 정한다.
            for (const auto& Tab : documents_) if (!Tab->CloseError().isEmpty()) return {{"canClose", false}};
            return {{"canClose", IsIdle()}};
        }
        if (Action == "recoveryList") {
            if (recoveryList_["loading"].toBool()) return recoveryList_;
            recoveryList_ = {{"loading", true}};
            auto* Watcher = new QFutureWatcher<storage::Result<std::vector<RecoverySnapshot>>>(this); ++recoveryWorkers_;
            connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher] {
                auto Result = Watcher->result(); Watcher->deleteLater(); --recoveryWorkers_;
                recoveryList_ = {{"loading", false}}; QJsonArray Entries;
                if (!Result.HasValue()) recoveryList_["error"] = QString::fromStdString(Result.Failure().code_);
                else for (const auto& Record : Result.Value()) Entries.append(QJsonObject{{"documentId", QString::fromStdString(Record.document_.id_)},
                    {"sourcePath", QString::fromStdString(Record.document_.source_.localPath_)}, {"revision", QString::number(Record.document_.revision_)},
                    {"path", QString::fromStdString(Record.snapshotPath_)}, {"utcMs", QString::number(Record.utcMs_)}});
                recoveryList_["entries"] = Entries; update(); tryFinishClose();
            });
            auto Recovery = recovery_; Watcher->setFuture(QtConcurrent::run([Recovery] { return Recovery->List(); })); return recoveryList_;
        }
        if (Action == "recover") {
            const auto RecoveryPath = QFileInfo(Request["path"].toString()).canonicalFilePath();
            const auto Root = QFileInfo(recoveryRoot_).canonicalFilePath();
            if (Root.isEmpty() || QFileInfo(RecoveryPath).absolutePath() != Root || !RecoveryPath.endsWith(".json")) return Error("document-recovery-path");
            const auto Restored = recoveryRoot_ + "/restored-" + QUuid::createUuid().toString(QUuid::Id128) + ".txt";
            return open(Restored, false, {}, false, RecoveryPath);
        }
        if (Action == "clipboardResult") {
            if (clipboardRequest_.isEmpty() || Request["token"] != clipboardRequest_["token"] || !Request["accepted"].isBool()) return Error("document-clipboard-token");
            auto Target = find(clipboardRequest_["documentId"].toString()); const auto Mode = clipboardRequest_["mode"].toString();
            const bool Current = Target && QString::number(Target->Revision()) == clipboardRequest_["generation"].toString();
            if (Request["accepted"].toBool() && Current) {
                if (Mode == "cut")Target->pane_->ApplyClipboard(Mode,{},clipboardSelection_);
                if (Mode == "paste") { const auto Text = Request["text"].toString(); if (Text.toUtf8().size() > 64 * 1024 || clipboardSelection_["bytes"].toString().size() > int(((HostChunkLimit + 2) / 3) * 4)) return Error("document-clipboard-budget"); Target->pane_->ApplyClipboard(Mode,Text,clipboardSelection_); }
            }
            clipboardRequest_ = {}; update(); return {{"accepted", true}};
        }
        auto Tab = find(Request["documentId"].toString()); if (!Tab) return Error("document-stale-id");
        if (Request.contains("generation") && Request["generation"].toString() != QString::number(Tab->session_->Snapshot().generation_)) return Error("document-stale-generation");
        if (Request.contains("revision") && Action != "commitSave" && Action != "saveRead" && Request["revision"].toString() != QString::number(Tab->Revision())) return Error("document-stale-revision");
        if (Tab->viewer_.parking_) return Error("document-session-busy");
        if (Action == "compareSessionOriginal") {
            if (!Tab->viewer_.detached_ || !Tab->recovered_) return Error("document-session-unavailable");
            compareSessionOriginal(Tab);
            return {{"accepted", true}};
        }
        if (Action == "archiveImageResult") {
            if (Tab->archiveImageStep_.isEmpty() || Request["request"] != Tab->archiveImageStep_["request"]) return {{"accepted", false}};
            Tab->archiveImageStep_ = {};
            const auto Path = Request["path"].toString(), Token = Request["sourceToken"].toString();
            if (QFileInfo(Path).isAbsolute() && Token.size() == 32)
                loadAdjacentImage(Tab, Path, Token, Request["displayName"].toString(), Request["entry"].toString());
            else {
                Tab->navigating_ = false;
                Tab->pane_->setEnabled(true);
                Tab->error_ = Request["failure"].toString();
                if (active() == Tab) Tab->pane_->Focus();
                update();
                tryFinishClose();
            }
            return {{"accepted", true}};
        }
        if (Action == "cancel") { Tab->session_->Cancel(); Tab->cancellation_->request_stop();if (Tab->largeTextPrompt_) QMetaObject::invokeMethod(Tab->largeTextPrompt_.data(), &QDialog::reject, Qt::QueuedConnection);Tab->queuedSave_.reset();Tab->composingSave_=false;Tab->pane_->Cancel(); return {{"accepted", true}}; }
        if (Action == "reload") { if (Tab->Dirty() && !Request["discard"].toBool()) return Error("document-reload-dirty"); load(Tab, Request["discard"].toBool()); return {{"accepted", true}}; }
        if(Tab->pane_->IsProcessDocument()&& !(Tab->pane_->CanEditEpub() && (Action=="saveAs" || Action=="save")) && (Action=="save"||Action=="saveAs"||Action=="prepareSave"))return Error(Tab->pane_->IsEpub()?"epub-read-only":"document-edit-in-hypereditor");
        if (Action == "close") {
            if (const auto Reason = Tab->CloseError(Request["discard"].toBool()); !Reason.isEmpty()) return Error(Reason);
            retire(Tab, Request["discard"].toBool()); update(); return {{"accepted", true}};
        }
        if (Tab->loading_ || Tab->navigating_ || !Tab->pane_) return Error("document-not-ready");
        if (!panelBar_ && property("hc.compactPreview").toBool()) {
            static const QSet<QString> Navigation{"activate", "selectAll", "text.find", "pdf.page", "pdf.step", "pdf.search", "office.step"};
            if (!Navigation.contains(Action) && !(Action == "clipboard" && Request["mode"] == "copy"))
                return Error("document-edit-unavailable");
        }
        if (Action == "activate") { activate(Tab); Tab->pane_->Focus(); }
        else if(Action=="editHwp")return editHwp(Tab);
        else if(Action=="editEpub")return editEpub(Tab);
        else if (Action == "replaceText") {
            if (!Request["text"].toString().isValidUtf16()) return Error("p0-utf8-text-required");
            if(Tab->pane_->ViewId()!="text")return Error("document-text-command-on-binary");
            if (!Request["text"].isString() || Request["text"].toString().contains(QChar::Null)) return Error("p0-text-byte-limit");
            if (Tab->pane_->IsReadOnly()) return Error("document-edit-unavailable");
            auto Result=Tab->pane_->Execute(Request);if(Result.contains("error"))return Result;
        }
        else if (Action == "clipboard") return clipboard(Tab, Request["mode"].toString());
        else if (Action == "selectAll") Tab->pane_->Execute(Request);
        else if (Action == "undo") Tab->pane_->Undo();
        else if (Action == "redo") Tab->pane_->Redo();
        else if (Action == "save") {
            if (Tab->broker_) return prepareSave(Tab);
            if(Tab->activeSave_)save(Tab,Tab->activeSave_->destination_,Tab->activeSave_->overwrite_,Tab->activeSave_->original_ && Tab->pane_->CanEditEpub());
            else save(Tab,Tab->path_,Tab->pane_->IsEpub()?false:Request["overwrite"].toBool(),Tab->pane_->CanEditEpub());
        }
        else if (Action == "chooseSaveAs" && hosted_) {
            auto* SaveAs = findChild<QAction*>("saveDocumentAs");
            if (!SaveAs || !SaveAs->isEnabled()) return Error("document-edit-unavailable");
            SaveAs->trigger();
        }
        else if (Action == "saveAs") save(Tab, Request["path"].toString(), Request["overwrite"].toBool());
        else if (Action == "prepareSave") return prepareSave(Tab);
        else if (Action == "saveRead") {
            bool Valid = false; const auto Offset = Request["offset"].toString().toULongLong(&Valid);
            const auto Count = Request["count"].toInt();
            if (!Tab->pending_ || Request["saveToken"].toString() != Tab->pendingToken_ || !Valid
                || Offset > Tab->pendingSize() || Count <= 0 || Count > int(HostChunkLimit)) return Error("document-save-stream-fields");
            const auto* Text = Tab->pending_->textSnapshot_ ? &*Tab->pending_->textSnapshot_ : nullptr;
            const auto Chunk = Text ? QByteArray::fromStdString(Text->SerializedRange(std::size_t(Offset), Count))
                : Tab->pendingBytes_.mid(qsizetype(Offset), Count);
            return {{"bytes", QString::fromLatin1(Chunk.toBase64())}, {"offset", QString::number(Offset)},
                {"eof", Offset + quint64(Chunk.size()) == Tab->pendingSize()}};
        }
        else if (Action == "archiveResult") {
            if (!Tab->archiveUpdating_) return Error("archive-update-not-pending");
            Tab->archiveUpdating_ = false;
            if (Request["committed"].toBool()) {
                Tab->archivePending_ = false; retire(Tab, true);
            } else {
                closingWorkspace_ = false; Tab->closeRequested_ = false; Tab->pane_->SetReadOnly(false);
                Tab->error_ = Request["error"].toString("archive-update-failed");
                ShowShellError(tr("압축 파일에 반영하지 못했습니다. 다시 닫아 재시도하거나 다른 위치에 저장하십시오.\n편집본: %1\n%2")
                    .arg(Tab->archiveDraft_, Tab->error_));
            }
        }
        else if (Action == "commitSave") {
            if (!Tab->pending_ || Tab->pendingToken_.isEmpty() || Request["saveToken"].toString() != Tab->pendingToken_
                || Request["revision"].toString() != QString::number(Tab->pending_->revision_) || !Request["committed"].isBool()) return Error("document-stale-save-token");
            DocumentSaveResult Result; Result.committed_ = Request["committed"].toBool();
            if (!Result.committed_) {
                const auto Category = Request["errorCategory"].toInt(int(storage::ErrorCategory::Unavailable));
                Result.error_ = storage::Error{Category >= 0 && Category <= int(storage::ErrorCategory::Internal)
                    ? storage::ErrorCategory(Category) : storage::ErrorCategory::Unavailable, Request["error"].toString("document-source-save-failed").toStdString()};
            }
            if (Request["cleanupWarning"].toBool()) Result.cleanupErrors_.push_back({storage::ErrorCategory::Unavailable, "document-saved-cleanup-warning"});
            const auto Revision = Tab->pending_->revision_;
            if (!Tab->session_->CompleteSave(*Tab->pending_, std::move(Result))) return Error("document-stale-save-token");
            verifyTextEquality(Tab);
            Tab->pendingToken_.clear(); Tab->pendingBytes_.clear(); Tab->pending_.reset();
            if (Request["committed"].toBool()) {
                Tab->archivePending_ = Request["archivePending"].toBool(); Tab->archiveDraft_ = Request["draftPath"].toString();
                // 저장 중에 들어온 선택 따라가기 요청도 원본 반영을 건너뛰고 문서를 교체할 수 없다.
                if (Tab->hostSlot_ && Tab->archivePending_) pendingHostOpen_ = {};
                if (Tab->viewer_.lock_) {
                    Tab->input_.hash_ = QByteArray::fromHex(Tab->pendingHash_);
                    Tab->recoveryNotice_.clear();
                }
                Tab->checkpointedRevision_ = std::numeric_limits<std::uint64_t>::max();
                cleanupRecovery(Tab, Revision);
                if (Tab->closeAfterSave_ && !Tab->Dirty()) { Tab->closeAfterSave_ = false; closeTab(int(std::distance(documents_.begin(), std::find(documents_.begin(), documents_.end(), Tab)))); } else Tab->closeAfterSave_ = false;
            }
            else { Tab->closeAfterSave_ = false; closingWorkspace_ = false; }
        }
        else {auto Result=Tab->pane_->Execute(Request);if(Result.contains("error"))return Result;}
        update(); tryFinishClose(); return {{"accepted", true}};
    }
    QJsonObject DocumentWorkspaceWidget::editHwp(const std::shared_ptr<Tab>& Tab)
    {
        if(!Tab||!Tab->pane_->UsesDocumentWebHelper()||Tab->loading_||Tab->pane_->IsBusy()||!Tab->pane_->ViewState()["ready"].toBool())return Error("document-edit-unavailable");
        if(!editRequest_.isEmpty())return Error("document-edit-busy");
        if(hosted_){
            editRequest_={{"token",QUuid::createUuid().toString(QUuid::Id128)},{"documentId",Tab->id_},
                {"generation",QString::number(Tab->session_->Snapshot().generation_)}};
        }else{
            const auto Program=QCoreApplication::applicationDirPath()+"/HyperEditor.exe";
            if(!QProcess::startDetached(Program,{IsOfficeDocumentFormat(Tab->input_.viewId_) ? "--office-edit" : "--rhwp-edit","--config-dir",QFileInfo(settingsPath_).absolutePath(),"--",Tab->path_}))return Error("document-editor-start-failed");
        }
        update();return {{"accepted",true}};
    }
    QJsonObject DocumentWorkspaceWidget::editEpub(const std::shared_ptr<Tab>& Tab)
    {
        if(!Tab || !hosted_ || !Tab->pane_->IsEpub() || Tab->loading_ || Tab->pane_->IsBusy() || !Tab->pane_->ViewState()["ready"].toBool())return Error("document-edit-unavailable");
        if(!editRequest_.isEmpty())return Error("document-edit-busy");
        const auto State=Tab->pane_->ViewState()["epub"].toObject();
        editRequest_={{"token",QUuid::createUuid().toString(QUuid::Id128)},{"documentId",Tab->id_},
            {"generation",QString::number(Tab->session_->Snapshot().generation_)},{"format","epub"},
            {"locator",State["locator"]},{"chapter",State["chapterIndex"]},{"appearance",epubui::EditorAppearance()}};
        update();return {{"accepted",true}};
    }
    void DocumentWorkspaceWidget::update()
    {
        if (externalWatcher_) {
            QStringList Paths;
            for (const auto& Tab : documents_) if (!Tab->closed_ && !Tab->loading_ && !Tab->remote_ &&
                // A restored video is opened only by explicit playback. Resume
                // watching with a fresh baseline after a successful reopen.
                (Tab->pane_->Video() ? !Tab->pane_->Video()->Temporary() && Tab->error_ != "document-external-missing"
                    : Tab->originalAuthority_ && !Tab->broker_ && Tab->sourceToken_.isEmpty())) Paths.append(Tab->path_);
            externalWatcher_->setWatchedFiles(Paths);
        }
        for (const auto& Tab : documents_) {
            if (Tab->closed_ || !Tab->dock_) continue;
            const auto Name = documentName(*Tab);
            // The tab has its own tooltip. A tooltip on the dock would also appear over its contents.
            // 빠른 보기는 바깥 패널의 탭이 이름을 보인다. 문서가 하나면 안쪽 탭 줄은 같은 이름을 한 번 더 적을 뿐이다.
            if (inHostPreview() && tabbed_ && !property("hc.compactPreview").toBool())
                Tab->dock_->setFeature(fm::dock::DockWidget::NoTab, documents_.size() == 1);
            Tab->dock_->setTitle(Name + (Tab->Dirty() || (!Tab->loading_ && Tab->pane_->SqliteDirty()) ? " *" : "") + (Tab->loading_ ? tr(" · 여는 중") : ""));
            // 오류는 이름 뒤 빨간 점(Carbon 시안 er-10 .dtab) — 탭 도구 설명 · 접근성 이름에는 '오류'를 글로 남긴다(fmdock errorText).
            Tab->dock_->setErrorText(Tab->session_->Snapshot().error_ || !Tab->error_.isEmpty() ? tr("오류") : QString());
            // 다른 프로세스 창(미리보기 · EPUB · 한글)은 끄는 동안 grab()으로 그릴 수 없다: 끌기 미리보기는 틀만.
            if (auto* Video = Tab->pane_->Video()) {
                if (auto* Area = Tab->dock_->dockArea())
                    Video->SetHiddenTab(Area->currentDockWidget() != Tab->dock_);
            }
            Tab->dock_->setNativeContent(Tab->pane_->IsProcessDocument() || Tab->pane_->HasPreview());
            if (Tab->previewDock_) Tab->previewDock_->setTitle(tr("%1 미리보기").arg(Name));
            for (auto* Host : std::as_const(toolHosts_)) Host->RenameOwner(Tab->id_, Name);
        }
        collectToolPanels();
        syncToolViews();
        if (hosted_ && !property("hc.quickPreview").toBool()) {
            const auto Owner = active();
            ApplyVideoTabFonts(docks_, Owner && Owner->pane_->IsVideo());
        }
        auto Tab = active();
        if (readingFullscreenDocks_ && Tab && Tab->pane_->ViewId() == "pdf")
            if (auto* Pdf = Tab->pane_->findChild<QPDFView*>()) Pdf->SetFullscreen(true);
        if (readingFullscreenDocks_ && Tab && Tab->pane_->ViewId() == "image") Tab->pane_->SetImageFullscreen(true);
        if(epubFullscreen_ && (!Tab || !Tab->pane_->IsEpub()))toggleEpubFullscreen();
        if (hostFullscreen_ && Tab && !Tab->loading_ && Tab->pane_->HasPreview() && !Tab->pane_->IsPreviewOnly()) Tab->pane_->SetPreviewOnly(true);
        // 미리보기 전체 화면: 옮겨 간 탭이 Markdown 이나 reST 면 그 미리보기를 이어서 보여 주고, 아니면 나온다.
        if(previewFullscreen_) {
            if(!Tab || Tab->loading_ || !Tab->pane_->HasPreview())togglePreviewFullscreen();
            else {
                for(const auto& Item:documents_)if(Item!=Tab && Item->pane_->IsPreviewOnly())Item->pane_->SetPreviewOnly(false);
                if(!Tab->pane_->IsPreviewOnly())Tab->pane_->SetPreviewOnly(true);
            }
        }
        if (Tab) {
            workspace_.Activate(Tab->id_.toStdString());
            if(!findChild<ImageFullscreen*>("imageFullscreen")->Active()) {
                auto Contribution=Tab->pane_->Contribution();
                if(Tab->pane_->IsEpub())Contribution.menuActions_=Tab->pane_->IsEpubEditing() && Tab->pane_->EpubEditor()?Tab->pane_->EpubEditor()->MenuActions():findChild<QMenu*>("epubCommands")->actions();
                // 빠른 보기의 이미지 · 만화는 그림만 둔다. 명령은 오른쪽 단추 메뉴와 전체 화면 막대에 있다.
                if (inHostPreview()) Contribution.bare_ = Tab->pane_->Kind() == DocumentViewKind::None
                    ? IsImageFile(Tab->path_) || IsImageBook(Tab->path_) : Tab->pane_->ViewId() == "image";
                chrome_->SetActive(std::move(Contribution));
            }
        }
        else chrome_->SetActive({});
        applyKind(Tab ? Tab->pane_->Kind() : DocumentViewKind::None);
        updateTitle();
        if (auto* Conflict = findChild<QAction*>("resolveDocumentConflict", Qt::FindDirectChildrenOnly))
            Conflict->setVisible(Tab && Tab->session_->Snapshot().saveState_ == DocumentSaveState::Conflict);
        auto Capability = Tab ? Tab->session_->Capabilities() : DocumentCapabilities{};
        if(Tab && Tab->pane_->IsProcessDocument()){Capability.save_=Tab->originalSave_ && Tab->pane_->CanEditEpub();Capability.saveAs_=Tab->pane_->CanEditEpub();Capability.undo_=Tab->pane_->CanUndo();Capability.redo_=Tab->pane_->CanRedo();}
        if (Tab && Tab->input_.prefixTotal_ >= 0) Capability.save_ = Capability.saveAs_ = false;
        for (const auto& Item : {std::pair{"saveDocument", Capability.save_ || Capability.saveAs_},
            std::pair{"saveDocumentAs", Capability.saveAs_}, std::pair{"undoDocument", Capability.undo_}, std::pair{"redoDocument", Capability.redo_},
            std::pair{"closeDocument", Capability.close_ && Tab && !Tab->checkpointing_},
            std::pair{"resolveDocumentConflict", Tab && Capability.view_ && Tab->session_->Snapshot().saveState_ == DocumentSaveState::Conflict}, std::pair{"cancelDocument", hotExitClosing_ || Capability.cancel_ || (Tab && (Tab->composingSave_ || Tab->pane_->IsBusy()))},
            std::pair{"reloadDocument", Tab && !Tab->saving_ && Tab->pendingToken_.isEmpty()}}) {
            if (auto* Action = findChild<QAction*>(Item.first)) Action->setEnabled(Item.second);
        }
        if(Tab && Tab->activeSave_)findChild<QAction*>("saveDocument")->setEnabled(true);
        const bool Hwp=Tab&&Tab->pane_->UsesDocumentWebHelper();
        auto* EditHwp=findChild<QAction*>("editHwpDocument");EditHwp->setVisible(Hwp);
        if (Hwp) EditHwp->setText(tr("%1 편집").arg(Tab->pane_->ViewId().toUpper()));
        EditHwp->setEnabled(Hwp&&!Tab->loading_&&!Tab->pane_->IsBusy()&&Tab->pane_->ViewState()["ready"].toBool()&&editRequest_.isEmpty());
        if(Hwp || (Tab && Tab->pane_->IsSqlite())){
            findChild<QAction*>("saveDocument")->setEnabled(!Hwp && !Tab->loading_ && Tab->pane_->SqliteDirty());findChild<QAction*>("saveDocumentAs")->setEnabled(false);
        }
        if(Tab&&Tab->pane_->IsEpub()){
            // Both commands apply and validate; only an authoritative local source permits original Save.
            // Draft writes and discovery do not mutate the live source and may overlap a save.
            const bool CanSave = !hosted_ && !Tab->loading_ && !Tab->saving_ && !Tab->choosingSavePath_ && Tab->pendingToken_.isEmpty() && Tab->pane_->CanPrepareEpubSave();
            findChild<QAction*>("saveDocument")->setEnabled(CanSave && Tab->originalSave_ || bool(Tab->activeSave_));findChild<QAction*>("saveDocumentAs")->setEnabled(CanSave);
        }
        if(auto* Reopen=findChild<QAction*>("epubReopenDocument"))Reopen->setVisible(Tab && Tab->pane_->IsEpub() && Tab->pane_->Part<QAction>("epubReopen"));
        findChild<QAction*>("printDocument")->setEnabled(Tab&&!Tab->pane_->IsVideo()&&!IsOfficeDocumentFormat(Tab->pane_->ViewId())&&(!Tab->pane_->HasPreview()||Tab->pane_->PreviewSourceVisible())&&!Tab->pane_->IsEpub()&&!Tab->loading_&&!Tab->pane_->IsBusy()&&(!Hwp||Tab->pane_->ViewState()["ready"].toBool()));
        findChild<QAction*>("previewDocument")->setEnabled(Tab&&!Tab->pane_->IsVideo()&&(!Tab->pane_->HasPreview()||Tab->pane_->PreviewSourceVisible())&&!Tab->pane_->IsEpub()&&!Hwp&&!Tab->loading_&&!Tab->pane_->IsBusy());
        for (auto* Action : findChildren<QAction*>()) {
            const auto Id = Action->property("documentCommandId").toString();
            const auto Scope=DocumentShortcutRegistry::ScopeOf(Id);
            if(Scope=="markdown" || Scope=="rst")Action->setEnabled(Tab && !Tab->loading_ && Tab->pane_->CanRunViewCommand(Id));
            if(Scope=="epub")Action->setEnabled(Tab && !Tab->loading_ && Tab->pane_->IsEpub() && !Tab->pane_->IsEpubEditing());
            // Editor-owned actions retain their resource/selection eligibility during status polling.
            if(Scope.startsWith("epub-edit") && Action->parent()==this)Action->setEnabled(Tab && !Tab->loading_ && Tab->pane_->IsEpubEditing());
            if(Scope=="image" || Scope.startsWith("image.") || Scope=="pdf")Action->setEnabled(Tab && !Tab->loading_);
            // 쿼리 탭 · 그리드 상태는 키를 누를 때 판정한다(라우터 조건 · RunViewCommand). 상태 갱신 타이머를 기다리지 않게 켜 둔다.
            if(Scope=="sqlite" || Scope.startsWith(QLatin1String("sqlite.")))Action->setEnabled(Tab && !Tab->loading_ && Tab->pane_->IsSqlite());
            if (Id.startsWith("text.") || QStringList{"edit.cut", "edit.copy", "edit.paste", "edit.selectAll"}.contains(Id))
                Action->setEnabled(Tab && !Tab->loading_ && ((Tab->pane_->ViewId() == "text"
                    && ((Id != "edit.cut" && Id != "edit.paste" && Id != "text.replace") || !Tab->pane_->IsReadOnly())) || Tab->pane_->IsEpubEditing()));
            if (Id == "file.new" || Id == "file.newText" || Id == "file.newMarkdown" || Id == "file.newRst" || Id == "file.newSphinxProject" || Id == "file.newImage")
                Action->setEnabled((hosted_ || documents_.size() < 16) && (tabbed_ || documents_.empty()));
            // HyperViewer hands a new EPUB to HyperEditor: no tab of its own.
            if (Id == "file.newEpub") Action->setEnabled(!epubCreating_ && (hosted_ || ((documents_.size() < 16) && (tabbed_ || documents_.empty()))));
            if(Tab&&Tab->pane_->HasPreview()&&!Tab->pane_->PreviewSourceVisible()&&(Id.startsWith("text.")||Id.startsWith("edit.")))Action->setEnabled(Id=="text.find"||Id=="edit.copy"||Id=="edit.selectAll");
            if (Id == "tab.next" || Id == "tab.previous") {
                int Open = 0; if (auto* Area = Tab ? Tab->dock_->dockArea() : nullptr) for (auto* Dock : Area->openDockWidgets()) Open += tabOf(Dock) && tabOf(Dock)->dock_ == Dock;
                Action->setEnabled(tabbed_ && Open > 1);
            }
        }
        if ((!panelBar_ && property("hc.compactPreview").toBool()) || (Tab && Tab->pane_->IsVideo())) {
            for (const auto* Name : {"saveDocument", "saveDocumentAs", "editHwpDocument", "epubEdit", "undoDocument", "redoDocument"})
                if (auto* Action = findChild<QAction*>(Name, Qt::FindDirectChildrenOnly)) Action->setEnabled(false);
        }
        refreshStatusFields();
        placeStartPage(); syncToolbarRow();
        if (panelBar_) syncPanelBar();
        if (auto* Beside = findChild<QAction*>("view.previewBeside", Qt::FindDirectChildrenOnly))
            Beside->setEnabled(Tab && !Tab->loading_ && tabbed_ && (Tab->pane_->CanTakePreview() || Tab->previewDock_));
        findChild<ImageFullscreen*>("imageFullscreen")->UpdateStatus();
        refreshExplorer();
        fitInitialComicWindow();
        emit StateChanged();
    }
    void DocumentWorkspaceWidget::refreshStatusFields()
    {
        const auto Tab = active();
        auto Capability = Tab ? Tab->session_->Capabilities() : DocumentCapabilities{};
        if (Tab && Tab->pane_->IsProcessDocument()) {
            Capability.save_ = Tab->originalSave_ && Tab->pane_->CanEditEpub();
            Capability.saveAs_ = Tab->pane_->CanEditEpub();
        }
        QList<DocumentStatusField> Fields;
        // The overlay follows the active tab: a switch shows that tab's operation at once, or clears.
        if(const auto Current=Tab?Tab->id_:QString();progressOverlay_&&Current!=progressTab_){progressTab_=Current;progressOverlay_->ShowCurrent(Tab?Tab->progress_:DocumentProgress{});}
        if(Tab) {
            if(!Tab->loading_)Fields=Tab->pane_->StatusFields();
            const auto State=Tab->session_->Snapshot();const auto View=Tab->pane_->ViewState();
            const bool Reading=View.contains("reading") || (Tab->pane_->IsProcessDocument()&&!Tab->pane_->IsEpubEditing());
            const bool ReadOnly=Tab->input_.sheet_ || (Tab->pane_->HasPreview()&&!Tab->pane_->PreviewSourceVisible()) || Reading || (Tab->pane_->ViewId()=="text"?View["readOnly"].toBool():!(Capability.save_||Capability.saveAs_));
            QString Mode=ReadOnly?tr("읽기 전용"):Tab->pane_->ViewId()=="pdf"?tr("주석 편집"):tr("편집");
            const auto Destination=Tab->remote_ ? tr("%1에 저장").arg(Tab->remote_->name_) : Tab->pane_->IsEpub()?(Tab->originalSave_?tr("현재 EPUB에 저장"):tr("사본 · 다른 이름으로 저장")):Tab->broker_?tr("원본 공급자에 저장"):Tab->originalSave_?tr("로컬 파일"):tr("사본 · 다른 이름으로 저장");
            // Where a save goes only shows when it is not the file itself (prototype "편집 · 사본으로 저장").
            const bool Panel=inHostPreview();
            // 미리보기만 보는 중에도 소스로 바꾸면 그대로 고칠 수 있다.
            if(Panel && Tab->pane_->HasPreview() && !Tab->pane_->IsReadOnly() && (Capability.save_||Capability.saveAs_))Mode=tr("편집");
            if(!ReadOnly && !Panel && !Tab->originalSave_)Mode+=Tab->broker_?tr(" · 원본 공급자에 저장"):tr(" · 사본으로 저장");
            const auto InputSize = Tab->input_.source_.size_;
            if (!Tab->loading_ && Tab->remote_) {
                Fields.insert((std::min)(qsizetype(1), Fields.size()), DocumentStatusField{"serverPath",
                    (hosted_ ? QString{} : QStringLiteral("● ")) + (Tab->remote_->server_.peer_ ? Tab->remote_->name_ + ' ' : QString{}) + Tab->remote_->display_, {}, Tab->remote_->name_, {}, true});
                if (hosted_ && Tab->remote_->ranges_ && !Tab->input_.sheet_) {
                    const auto Format = [](qint64 N) { return QLocale().formattedDataSize(N, 2, QLocale::DataSizeTraditionalFormat).replace("kB", "KB"); };
                    Fields.insert((std::min)(qsizetype(2), Fields.size()), DocumentStatusField{"received",
                        tr("%1 중 %2 읽음").arg(Format(InputSize), Format(Tab->remote_->ranges_->Received())), {}, {}, {}, true, true});
                }
            } else if(!Tab->loading_ && InputSize && !Tab->pane_->IsVideo()) {
                const auto Size=QLocale().formattedDataSize(qint64(InputSize));
                const auto Format=std::find_if(Fields.begin(),Fields.end(),[](const auto& Field){return Field.id_=="format";});
                if(Format!=Fields.end()){Format->text_+=" · "+Size;Format->detail_=tr("열 때의 파일 크기 %1").arg(Size);}
                else Fields.append(DocumentStatusField{"fileSize",Size,{},tr("열 때의 파일 크기"),{},false});
            }
            // 패널 안에서는 자리가 좁다: 바뀐 것이 없는 상태와 위쪽 줄에 이미 있는 값은 적지 않는다.
            if(Panel)Fields.removeIf([Tab, SourceShown=Tab->pane_->ViewId()=="text" && (!Tab->pane_->HasPreview() || Tab->pane_->PreviewSourceVisible())](const DocumentStatusField& Field) {
                return Field.id_==QLatin1String("rstDiag") || (Field.id_==QLatin1String("insert") && Tab->pane_->HasPreview()) || (SourceShown && Field.id_==QLatin1String("fileSize"))
                    || (!Field.essential_ && QStringList{"render","rstPreview","rstEnv"}.contains(Field.id_));
            });
            if(!Tab->remote_&&Tab->pane_->ViewId()=="text"&&InputSize >= 32ull * 1024 * 1024)
                Fields.append(DocumentStatusField{"largeFile",tr("대용량 문서"),{},tr("편집·검색에 시간이 걸릴 수 있습니다."),{},false});
            // SQLite 작업 창은 저장 대상이 없다(sqlite3 가 커밋으로 쓴다). 읽기 전용 표시는 작업 창이 낸다.
            if(!Tab->pane_->IsSqlite() && !Tab->pane_->IsVideo())Fields.append(DocumentStatusField{"mode",Mode,{},Destination,{},true,true});
            QString MessageText,Detail;
            using OverlayState=DocumentProgressOverlay::State;
            const auto Shown=progressOverlay_?progressOverlay_->CurrentState():OverlayState::Idle;
            // The overlay already says '여는 중' · '저장 중'; the right-hand item keeps only what outlives it.
            const bool Overlaid=progressOverlay_ && Tab->progress_.kind_!=DocumentProgress::Kind::None && progressOverlay_->CurrentToken()==Tab->progress_.token_
                && (Shown==OverlayState::Pending||Shown==OverlayState::Visible||Shown==OverlayState::Done||Shown==OverlayState::Cancelling);
            const auto Code=!Tab->error_.isEmpty()?Tab->error_:!View["error"].toString().isEmpty()?View["error"].toString():State.error_?QString::fromStdString(State.error_->code_):QString{};
            if(hotExitClosing_){MessageText=tr("종료 준비 · 복구 사본 보존 중…");Detail=tr("취소 명령으로 종료를 중단할 수 있습니다.");}
            else if(!shellError_.isEmpty()){MessageText=tr("⚠ 작업 오류");Detail=shellError_;}
            else if(Tab->reconnect_) Detail=Tab->remote_->name_;
            else if(State.saveState_==DocumentSaveState::Conflict){MessageText=tr("⚠ 원본 변경 충돌");Detail=Message("external-changed");}
            else if(!Code.isEmpty()){MessageText=State.saveState_==DocumentSaveState::Failed?tr("⚠ 저장 실패"):tr("⚠ 문서 오류");Detail=Message(Code);}
            else if(Tab->RecoveryOff()){MessageText=tr("⚠ 복구 꺼짐");Detail=Message("document-recovery-off");}
            else if (Tab->viewer_.detached_ && Tab->recovered_) {
                const auto& State = Tab->viewer_.comparison_;
                MessageText = State == "checking" ? tr("원본 비교 중…") : State == "changed" ? tr("원본 변경 · 사본")
                    : State == "unchanged" ? tr("원본 일치 · 사본") : tr("원본 확인 불가 · 사본");
                Detail = Tab->recoveryNotice_;
            }
            else if(!Tab->recoveryNotice_.isEmpty()){MessageText=tr("복구된 변경");Detail=Tab->recoveryNotice_;}
            else if((Tab->loading_||Tab->navigating_) && !Overlaid)MessageText=tr("여는 중…");
            else if(Tab->composingSave_)MessageText=tr("한글 조합 완료 후 저장…");
            else if(Tab->saving_||!Tab->pendingToken_.isEmpty())MessageText=Tab->queuedSave_?tr("저장 중 · 다음 저장 예약됨…"):Overlaid?QString():tr("저장 중…");
            else if(Tab->pane_->IsBusy())MessageText=tr("처리 중…");
            const auto Unsaved = tr("● 미저장");
            const bool EpubEditing = Tab->pane_->IsEpubEditing();
            if (Tab->Dirty()) MessageText += MessageText.isEmpty() ? Unsaved : tr(" · 미저장");
            if (EpubEditing || !MessageText.isEmpty()) {
                DocumentStatusField Status{"state", MessageText, {}, Detail, {}, true, true};
                if (Tab->viewer_.detached_ && Tab->recovered_) Status.command_ = "compareSessionOriginal";
                // Keep the right-hand fields in place on the first edit and when undo makes the book clean again.
                if (EpubEditing) Status.widthSamples_.append(Unsaved);
                Fields.append(std::move(Status));
            }
        } else Fields.append(DocumentStatusField{"empty",shellError_.isEmpty()?tr("파일을 열거나 최근 항목을 선택하십시오."):shellError_});
        statusFieldNames_.clear();for(const auto& Field:Fields)statusFieldNames_.append({Field.id_,Field.text_});
        if(Tab){
            const auto Hidden=chrome_->Settings()["statusHidden"].toObject()[viewKinds::Name(CurrentKind())].toArray();
            if(!Hidden.isEmpty())Fields.erase(std::remove_if(Fields.begin(),Fields.end(),[&Hidden](const auto& Field){return Field.id_!="mode"&&Field.id_!="state"&&Hidden.contains(Field.id_);}),Fields.end());
        }
        const auto* Video = Tab && !Tab->loading_ ? Tab->pane_->Video() : nullptr;
        auto* StatusLayout = statusSlot_->parentWidget()->layout();
        const int Inset = hosted_ && Video && Video->Toolbar() ? qMax(0, Video->mapTo(this, QPoint()).x() - 7) : 0;
        StatusLayout->setContentsMargins(Inset, 0, Video ? 1 : 8, 0);
        statusBar_->SetFields(Fields);statusSlot_->show();
        if (Video || statusBar_->property("hc.videoStatus").toBool()) {
            statusBar_->setProperty("hc.videoStatus", bool(Video));
            auto Colors = QPalette();
            if (Video) Colors.setColor(QPalette::Mid, Qt::transparent);
            statusBar_->setPalette(Colors);
            for (auto* Label : statusBar_->findChildren<QLabel*>(QString(), Qt::FindDirectChildrenOnly))
                Label->setAlignment(Qt::AlignVCenter | (Video ? Qt::AlignHCenter : Qt::AlignLeft));
        }
    }

    void DocumentWorkspaceWidget::refreshRecentMenu()
    {
        for (const auto& Action : std::exchange(recentActions_, {})) if (Action) { fileMenu_->removeAction(Action); Action->deleteLater(); }
        if (!recent_ || !fileMenu_) return;
        const int Count = qBound(0, PreferenceValue(appliedPreferences_,"recent/menuCount").toInt(), 15);
        if (recentAnchor_) recentAnchor_->setVisible(Count > 0);
        RecentMenuHandlers Handlers;
        Handlers.open_ = [this](const RecentDocument& Document) { openRecent(Document); };
        Handlers.showAll_ = [this] { showRecentDialog(); };
        Handlers.clear_ = [this] { clearRecent(); };
        for (auto* Action : AppendRecentSection(fileMenu_, recent_->Entries(), Count, Handlers)) recentActions_.append(Action);
        fileMenu_->setToolTipsVisible(true);
    }
    void DocumentWorkspaceWidget::recordRecent(const std::shared_ptr<Tab>& Tab)
    {
        if (!recent_ || !Tab || !Tab->pane_ || Tab->path_.isEmpty()) return;
        const auto View = Tab->pane_->ViewState();
        RecentRecordContext Context;
        Context.enabled_ = PreferenceValue(appliedPreferences_,"recent/enabled").toBool();
        Context.temporarySource_ = !Tab->temporarySource_.isEmpty();
        Context.brokerCopy_ = Tab->broker_ || !Tab->sourceToken_.isEmpty();
        // A hosted viewer opens local files through its slot: the path is still the user's file.
        Context.originalAuthority_ = Tab->originalAuthority_ || Tab->IsLocalVolume() || (Tab->hostSlot_ && !Context.brokerCopy_);
        Context.recovered_ = Tab->recovered_;
        Context.failed_ = Tab->session_->Snapshot().lifecycle_ != DocumentLifecycle::Ready;
        Context.privateReading_ = View["reading"].toObject()["private"].toBool() || qApp->property("privateReading").toBool()
            || View["epub"].toObject()["profile"].toObject()["privateReading"].toBool();
        if (auto* Video = Tab->pane_->Video()) {
            if (Video->Temporary()) return;
            Context.brokerCopy_ = false;
            Context.originalAuthority_ = true;
        }
        if (!ShouldRecordRecent(Context)) return;
        RecentDocument Document;
        Document.path_ = Tab->path_; Document.viewId_ = Tab->pane_->ViewId(); Document.openedAt_ = QDateTime::currentDateTime();
        Document.encoding_ = Tab->encodingOverride_;
        switch (Tab->pane_->Kind()) {
            case DocumentViewKind::MarkdownPreview: case DocumentViewKind::MarkdownEdit:
                Document.kind_ = MarkdownDocumentView::IsHtmlPath(Tab->path_) ? "html" : "markdown"; Document.markdownView_ = View["markdown"].toObject()["mode"].toString(); break;
            case DocumentViewKind::RstPreview: case DocumentViewKind::RstEdit:
                // 보기 방식은 Markdown 과 같은 칸( markdownView_ )에 적는다: preview · source · split.
                Document.kind_ = "rst"; Document.markdownView_ = View["rst"].toObject()["mode"].toString(); break;
            case DocumentViewKind::Pdf: Document.kind_ = "pdf"; Document.pdfPage_ = View["page"].toInt() + 1; break;
            case DocumentViewKind::Image: Document.kind_ = "image"; Document.imageMode_ = "single"; break;
            case DocumentViewKind::Comic: case DocumentViewKind::Webtoon: {
                const auto Reading = View["reading"].toObject();
                Document.kind_ = Tab->pane_->Kind() == DocumentViewKind::Webtoon ? "webtoon" : "comic"; Document.imageMode_ = Document.kind_;
                Document.readingPage_ = Reading["page"].toInt() + 1; Document.readingPageCount_ = Reading["pageCount"].toInt();
                break;
            }
            case DocumentViewKind::EpubRead: case DocumentViewKind::EpubEdit:
                Document.kind_ = "epub"; Document.epubMode_ = Tab->pane_->IsEpubEditing() ? "edit" : "read"; break;
            case DocumentViewKind::Hwp: Document.kind_ = Tab->pane_->ViewId(); break;
            case DocumentViewKind::Sqlite: Document.kind_ = "sqlite"; break;
            case DocumentViewKind::Video: Document.kind_ = "video"; break;
            default: Document.kind_ = "text"; break;
        }
        recent_->Record(std::move(Document));
    }
    void DocumentWorkspaceWidget::openRecent(const RecentDocument& Document)
    {
        // 최근 워크스페이스(폴더): HyperEditor 는 워크스페이스로 열고, HyperViewer 는 HyperEditor 에 넘긴다.
        if (Document.kind_ == QLatin1String("folder") && (RemotePath(Document.path_) || QFileInfo(Document.path_).isDir())) {
            openInEditor(Document.path_, true);
            return;
        }
        if (!RemotePath(Document.path_) && !QFileInfo::exists(Document.path_)) {
            auto* Box = new hc::ui::MessageDialog(QMessageBox::Question, tr("최근 항목"),
                tr("%1을(를) 찾을 수 없습니다 — 목록에서 제거할까요?").arg(QDir::toNativeSeparators(Document.path_)), QMessageBox::Yes | QMessageBox::No, this);
            Box->setAttribute(Qt::WA_DeleteOnClose);
            connect(Box, &QMessageBox::finished, this, [this, Key = Document.Key()](int Result) { if (Result == QMessageBox::Yes && recent_) recent_->Remove(Key); });
            Box->open(); return;
        }
        pendingOpenEncoding_ = CanonicalEncodingName(Document.encoding_);
        // HyperViewer replaces its current document; HyperEditor opens a tab (or goes to the open one).
        const auto Reply = hosted_ ? open(Document.path_, true, {}, false) : openByUser(Document.path_);
        pendingOpenEncoding_.clear();
        if (Reply.contains("error")) { ShowShellError(Message(Reply["error"].toString())); return; }
        if (Reply["duplicate"].toBool()) return;
        if (auto Tab = find(Reply["documentId"].toString())) {
            auto Restore = Document; if (hosted_) Restore.epubMode_.clear();
            Tab->restore_ = Restore;
        }
    }
    void DocumentWorkspaceWidget::showRecentDialog()
    {
        if (!recent_) return;
        if (!recentDialog_) {
            recentDialog_ = new RecentDocumentsDialog(recent_, this); recentDialog_->setAttribute(Qt::WA_DeleteOnClose);
            connect(recentDialog_, &RecentDocumentsDialog::OpenRequested, this, [this](const RecentDocument& Document) {
                if (recentDialog_) recentDialog_->close();
                openRecent(Document);
            });
        }
        recentDialog_->show(); recentDialog_->raise(); recentDialog_->activateWindow();
    }
    void DocumentWorkspaceWidget::clearRecent()
    {
        if (!recent_) return;
        // From the settings dialog the question belongs to that dialog, which is modal over the workspace.
        QWidget* Owner = preferences_ && preferences_->isVisible() ? static_cast<QWidget*>(preferences_.data()) : this;
        auto* Box = new hc::ui::MessageDialog(QMessageBox::Question, tr("최근 항목 지우기"), tr("고정하지 않은 최근 항목을 모두 지우시겠습니까?"),
            QMessageBox::Yes | QMessageBox::Cancel, Owner);
        Box->setAttribute(Qt::WA_DeleteOnClose);
        connect(Box, &QMessageBox::finished, this, [this](int Result) { if (Result == QMessageBox::Yes && recent_) recent_->Clear(false); });
        Box->open();
    }
    namespace
    {
        // 메뉴 아래, 문서 위의 한 줄. 문서와 같은 바탕이고 아래에 선이 있다.
        class PreviewToolRow final : public QWidget
        {
        public:
            explicit PreviewToolRow(QWidget* Parent) : QWidget(Parent)
            {
                setObjectName("documentPreviewToolRow");
                auto* Row = new QHBoxLayout(this); Row->setContentsMargins(8, 8, 8, 8); Row->setSpacing(0);
            }
        protected:
            void paintEvent(QPaintEvent*) override
            {
                const auto& Colors = fm::style::themeColorsFor(this);
                QPainter Painter(this);
                Painter.fillRect(rect(), Colors[fm::style::Token::Surface]);
                Painter.fillRect(QRect(0, height() - 1, width(), 1), Colors[fm::style::Token::Line]);
            }
        };
    }
    void DocumentWorkspaceWidget::panelCommand(const QString& Id)
    {
        auto Tab = active();
        if (!panelBar_ || !Tab || Tab->loading_) return;
        auto* Pane = Tab->pane_.data();
        if (Id == "editor") {
            if (!editRequest_.isEmpty()) return;
            if (Tab->Dirty()) {
                hc::ui::MessageDialog Dialog(QMessageBox::Question, tr("HyperEditor로 열기"),
                    tr("저장하지 않은 변경이 있습니다. 마지막 저장본을 열면 변경 내용은 이 탭에 남습니다."),
                    QMessageBox::Cancel, this);
                auto* Save = Dialog.addButton(tr("저장하고 열기(&S)"), QMessageBox::AcceptRole);
                auto* Saved = Dialog.addButton(tr("마지막 저장본 열기(&O)"), QMessageBox::ActionRole);
                auto* Action = findChild<QAction*>("saveDocument", Qt::FindDirectChildrenOnly);
                Save->setEnabled(Action && Action->isEnabled() && (Tab->broker_ || Tab->originalSave_));
                Dialog.exec();
                if (Tab->closed_ || Tab != active()) return;
                if (Dialog.clickedButton() == Save && Action) {
                    // 저장 응답이 돌아와 변경 표시가 사라져야 편집기를 연다.
                    Tab->editorAfterSave_ = true;
                    Action->trigger();
                    update();
                    return;
                }
                if (Dialog.clickedButton() != Saved) return;
            }
            if (Pane->IsEpub()) { editEpub(Tab); return; }
            if (Pane->UsesDocumentWebHelper()) { editHwp(Tab); return; }
            editRequest_ = {{"format", "panel"}, {"token", QUuid::createUuid().toString(QUuid::Id128)},
                {"documentId", Tab->id_}, {"generation", QString::number(Tab->session_->Snapshot().generation_)}};
        } else if (Id == "outline") {
            for (const auto& Item : Tab->toolPanels_)
                if (Item.kind_ == "outline" && Item.toggle_) {
                    panelOutline_ = !panelOutline_;
                    Item.toggle_->setChecked(panelOutline_);
                    syncPreviewTools();
                    break;
                }
        } else if (Id == "source" || Id == "preview" || Id == "split") {
            Pane->RunViewCommand((Pane->IsRst() ? "rst." : "markdown.") + Id);
        } else if (Id == "previous" || Id == "next") {
            const int Delta = Id == "next" ? 1 : -1;
            if (Pane->ViewId() == "pdf") Pane->Execute({{"action", "pdf.step"}, {"delta", Delta}});
            else if (Pane->IsEpub()) Pane->Execute({{"action", "epub.reader." + Id}});
            else Pane->Execute({{"action", "office.step"}, {"delta", Delta}});
        } else if (Id == "text.find") {
            if (auto* Action = shortcutRouter_->Find(Id)) Action->trigger();
        } else if (Id.startsWith("view.")) Pane->RunViewCommand(Id);
        else if (auto* Action = findChild<QAction*>(Id, Qt::FindDirectChildrenOnly); Action && Action->isEnabled())
            Action->trigger();
        update();
    }

    void DocumentWorkspaceWidget::syncPanelBar()
    {
        const auto Tab = active();
        if (Tab && Tab->pane_->HasBook()) Tab->pane_->SetBookFullscreen(hostFullscreen_);
        const bool Shown = Tab && !Tab->loading_ && !hostFullscreen_ && !Tab->pane_->IsVideo() && !Tab->pane_->HasBook();
        panelBar_->setVisible(Shown);
        if (!Shown) return;
        if (Tab->editorAfterSave_ && !Tab->saving_ && !Tab->composingSave_ && !Tab->choosingSavePath_
            && Tab->pendingToken_.isEmpty() && !Tab->queuedSave_) {
            Tab->editorAfterSave_ = false;
            if (!Tab->Dirty() && !Tab->archivePending_) QTimer::singleShot(0, this, [this, Tab] {
                if (!Tab->closed_ && active() == Tab && !Tab->Dirty()) panelCommand("editor");
            });
        }
        const auto* Pane = Tab->pane_.data();
        const auto Kind = Pane->IsRst() ? QStringLiteral("rst") : Pane->IsMarkdown() ? QStringLiteral("markdown") : Pane->ViewId();
        bool HasOutline = false;
        for (const auto& Item : Tab->toolPanels_) if (Item.kind_ == "outline" && Item.toggle_) {
            HasOutline = true;
            break;
        }
        const auto Enabled = [this](const char* Id) {
            auto* Action = findChild<QAction*>(QLatin1String(Id), Qt::FindDirectChildrenOnly);
            return Action && Action->isEnabled();
        };
        const auto Mode = Pane->HasPreview() ? Pane->ViewState()[Kind].toObject()["mode"].toString() : QString{};
        panelBar_->Sync(Kind, Mode, HasOutline, panelOutline_, Tab->Dirty() || Tab->archivePending_,
            Enabled("saveDocument"), Enabled("undoDocument"), Enabled("reloadDocument"), editRequest_.isEmpty() && !Tab->editorAfterSave_);
    }

    void DocumentWorkspaceWidget::syncToolbarRow()
    {
        if (!chrome_ || !toolbar_) return;
        // 문서 묶음이 여럿이면 공통 동작을 합칠 문서 도구모음을 하나로 정할 수 없다: 공통 도구모음은 창 위 한 줄로 둔다.
        // 빠른 보기는 문서가 하나뿐이라 한 줄로 합친다.
        const bool Single = inHostPreview();
        const auto Layout = Single ? QStringLiteral("single") : QStringLiteral("split");
        const auto Tab = active();
        QToolBar* ActiveBar = Tab && Tab->pane_ && !Tab->loading_ ? Tab->pane_->PrimaryToolbar() : nullptr;
        toolbar_->setVisible(toolbarVisible_ && (!Single || (Tab && !Tab->loading_ && !ActiveBar)));
        for (const auto& Each : documents_) {
            auto* Bar = Each->pane_ ? Each->pane_->PrimaryToolbar() : nullptr; if (!Bar) continue;
            const bool Shown = toolbarVisible_ && (!Single || Each == Tab);
            if (Bar->isHidden() == Shown) Bar->setVisible(Shown);
            if (Bar->property("documentCommonLayout").toString() == Layout) continue;
            Bar->setProperty("documentCommonLayout", Layout);
            for (auto* Action : Bar->actions()) {
                if (!Action->property("documentCommon").toBool()) continue;
                Bar->removeAction(Action);
                if (Action->objectName() == QLatin1String("documentCommonSeparator")) Action->deleteLater();
            }
            if (!Single) continue;
            Each->pane_->TrimPreviewToolbar();
            if (Each->pane_->ViewId() == "image" || Each->pane_->IsVideo()) continue;
            // 도구 줄은 접힌 도구 창과 고정한 개요 위까지 한 줄로 걸친다.
            const auto Place = qScopeGuard([this, Bar, Shown, Pane = Each->pane_.data()] {
                if (!previewRow_) {
                    previewRow_ = new PreviewToolRow(this);
                    auto* Rows = static_cast<QVBoxLayout*>(layout()); Rows->insertWidget(Rows->indexOf(docks_), previewRow_);
                }
                previewRow_->layout()->addWidget(Bar);
                Pane->FitPreviewToolbar();
                Bar->setVisible(Shown);
            });
            if (Each->pane_->ViewId() != "text" || Each->pane_->HasPreview()) continue;
            // Shared QActions: kind visibility and enablement follow the common toolbar.
            auto* First = Bar->actions().value(0);
            for (auto* Action : toolbar_->actions()) {
                if (!QStringList{"toolbar.saveDocument", "toolbar.undoDocument", "toolbar.redoDocument"}.contains(Action->objectName())) continue;
                Action->setProperty("documentCommon", true); Bar->insertAction(First, Action);
            }
            auto* Split = new QAction(Bar); Split->setSeparator(true); Split->setObjectName("documentCommonSeparator"); Split->setProperty("documentCommon", true);
            Bar->insertAction(First, Split);
        }
        if (previewRow_) {
            const auto* Bar = Tab && Tab->pane_ ? Tab->pane_->PrimaryToolbar() : nullptr;
            previewRow_->setVisible(toolbarVisible_ && Bar && Bar->parentWidget() == previewRow_);
        }
    }
    void DocumentWorkspaceWidget::showChromeMenu(const QPoint& Global, bool Toolbar)
    {
        refreshChromeChecks();
        QMenu Menu(this);
        for (const auto* Name : {"workspaceDisplayOptions", "view.toolbar", "view.statusBar"})
            if (auto* Action = findChild<QAction*>(QString::fromLatin1(Name))) Menu.addAction(Action);
        if (Toolbar) {
            Menu.addSeparator();
            for (const auto* Name : {"view.chromeViewOnly", "view.chromeReset"})
                if (auto* Action = findChild<QAction*>(QString::fromLatin1(Name))) Menu.addAction(Action);
        }
        Menu.exec(Global);
    }
    bool DocumentWorkspaceWidget::showDocumentMenu(fm::dock::DockWidget* Dock, const QPoint& Global)
    {
        // 도구 창과 ‘옆에 미리보기’ 탭은 도킹 관리자의 기본 메뉴(떼어 내기 · 자동 숨김 · 닫기)를 쓴다.
        using fm::dock::DropArea;
        const auto Target = tabOf(Dock);
        if (!Target || Target->dock_ != Dock) return false;
        activate(Target);
        auto* Area = Dock->dockArea();
        QList<fm::dock::DockWidget*> Group; if (Area) for (auto* Each : Area->openDockWidgets()) if (tabOf(Each)) Group.append(Each);
        const auto CloseDocks = [this](const QList<fm::dock::DockWidget*>& Docks) {
            for (auto* Each : Docks) if (auto Tab = tabOf(Each)) {
                if (Tab->dock_ != Each) { closePreviewBeside(Tab->id_); continue; }
                const auto At = std::find(documents_.begin(), documents_.end(), Tab); if (At != documents_.end()) closeTab(int(std::distance(documents_.begin(), At)));
            }
        };
        fm::ui::Menu Menu(this); Menu.setObjectName("documentTabMenu");
        if (auto* Close = findChild<QAction*>("closeDocument")) Menu.addAction(Close);
        const int Position = int(Group.indexOf(Dock));
        auto* Others = Menu.addAction(tr("다른 탭 닫기"), this, [CloseDocks, Group, Dock] { auto Rest = Group; Rest.removeAll(Dock); CloseDocks(Rest); });
        Others->setEnabled(Group.size() > 1);
        auto* Right = Menu.addAction(tr("오른쪽 탭 닫기"), this, [CloseDocks, Group, Position] { CloseDocks(Group.mid(Position + 1)); });
        Right->setEnabled(Position >= 0 && Position < Group.size() - 1);
        // 묶음 나누기 · 옮기기 · 떼어 내기: 끌어 놓기와 같은 결과를 메뉴로.
        Menu.addSeparator();
        const bool Movable = tabbed_ && Dock->hasFeature(fm::dock::DockWidget::Movable);
        const bool Splittable = Movable && Area && Area->openDockWidgetsCount() > 1;
        Menu.addAction(tr("오른쪽으로 분할"), this, [this, Dock] { if (auto* From = Dock->dockArea()) docks_->moveDockWidget(Dock, DropArea::Right, From); })->setEnabled(Splittable);
        Menu.addAction(tr("아래로 분할"), this, [this, Dock] { if (auto* From = Dock->dockArea()) docks_->moveDockWidget(Dock, DropArea::Bottom, From); })->setEnabled(Splittable);
        auto* Move = Menu.addMenu(tr("다른 묶음으로 옮기기"));
        QList<fm::dock::DockArea*> Targets;
        for (auto* Container : docks_->dockContainers()) for (auto* Each : Container->openedDockAreas()) {
            // openDockWidgets() 는 부를 때마다 새 목록이다: 한 목록의 처음과 끝을 써야 한다.
            const auto Open = Each->openDockWidgets();
            if (Each != Area && std::any_of(Open.cbegin(), Open.cend(), [this](auto* D) { return tabOf(D) != nullptr; })) Targets.append(Each);
        }
        for (auto* Each : Targets) {
            auto* Current = Each->currentDockWidget();
            const auto Label = Current ? Current->title() : tr("묶음");
            Move->addAction(Each->dockContainer() && Each->dockContainer()->isFloating() ? tr("%1 (떠 있는 창)").arg(Label) : Label, this,
                [this, Dock, Guard = QPointer<fm::dock::DockArea>(Each)] { if (Guard) docks_->moveDockWidget(Dock, DropArea::Center, Guard); });
        }
        Move->setEnabled(Movable && !Targets.isEmpty());
        Menu.addAction(tr("새 창으로 떼어 내기"), this, [Dock] { Dock->setFloating(); })
            ->setEnabled(Movable && Dock->hasFeature(fm::dock::DockWidget::Floatable) && !docks_->testConfigFlag(fm::dock::DockManager::NoTopLevelWindows)
                && !(Dock->isFloating() && Dock->dockContainer() && Dock->dockContainer()->openedDockWidgets().size() == 1));
        if (Target->pane_->HasPreview()) {
            Menu.addSeparator();
            if (auto* Beside = findChild<QAction*>("view.previewBeside", Qt::FindDirectChildrenOnly)) Menu.addAction(Beside);
        }
        Menu.addSeparator();
        const bool Local = Target->temporarySource_.isEmpty() && !Target->path_.isEmpty();
        const auto Native = QDir::toNativeSeparators(Target->path_);
        Menu.addAction(tr("경로 복사"), this, [Native] { QGuiApplication::clipboard()->setText(Native); })->setEnabled(Local);
        Menu.addAction(tr("파일 이름 복사"), this, [Native] { QGuiApplication::clipboard()->setText(QFileInfo(Native).fileName()); })->setEnabled(Local);
        if (!workspaceRoot_.isEmpty()) {
            const auto Relative = workspace::RelativeTo(workspaceRoot_, Target->path_);
            Menu.addAction(tr("상대 경로 복사"), this, [Relative] { QGuiApplication::clipboard()->setText(QDir::toNativeSeparators(Relative)); })->setEnabled(Local && !Relative.isEmpty());
        }
        Menu.addAction(tr("탐색기 패널에서 찾기"), this, [this, Path = Target->path_] {
            if (!explorerTool_ || !explorer_) return;
            explorerTool_->toggleView(true); explorerTool_->bringToFront();
            explorer_->SetActiveDocument(Path); explorer_->RevealActive(true);
        })->setEnabled(Local && explorer_ != nullptr);
        Menu.addAction(tr("Windows 탐색기에서 위치 열기"), this, [Native] {
            // HyperCommander has no select-path command line contract yet; Explorer /select is the stand-in (plan 6.4).
            QProcess::startDetached(QStringLiteral("explorer.exe"), {QStringLiteral("/select,") + Native});
        })->setEnabled(Local && QFileInfo::exists(Target->path_));
        Menu.addSeparator();
        if (auto* Reload = findChild<QAction*>("reloadDocument")) Menu.addAction(Reload);
        Menu.exec(Global);
        return true;
    }
    void DocumentWorkspaceWidget::showStatusMenu(const QPoint& Global)
    {
        // Per view kind: the fields a user hid (chrome settings "statusHidden": {kind: [id…]}).
        const auto Kind = viewKinds::Name(CurrentKind());
        const auto Hidden = chrome_->Settings()["statusHidden"].toObject()[Kind].toArray();
        const auto Store = [this, Kind](const QJsonArray& List) {
            auto Settings = chrome_->Settings(); auto All = Settings["statusHidden"].toObject();
            if (List.isEmpty()) All.remove(Kind); else All[Kind] = List;
            Settings["statusHidden"] = All;
            if (chrome_->ApplySettings(Settings)) { emit ChromeSettingsChanged(chrome_->Settings()); update(); }
        };
        QMenu Menu(this);
        auto* Heading = Menu.addAction(tr("상태표시줄 항목")); Heading->setEnabled(false);
        for (const auto& Field : statusFieldNames_) {
            if (Field.first == QLatin1String("mode") || Field.first == QLatin1String("state") || Field.first == QLatin1String("empty")) continue;
            auto* Item = Menu.addAction(Field.second); Item->setCheckable(true); Item->setChecked(!Hidden.contains(Field.first));
            connect(Item, &QAction::toggled, this, [this, Kind, Store, Id = Field.first](bool On) {
                auto List = chrome_->Settings()["statusHidden"].toObject()[Kind].toArray();
                for (qsizetype At = List.size(); At-- > 0;) if (List[At].toString() == Id) List.removeAt(At);
                if (!On) List.append(Id);
                Store(List);
            });
        }
        Menu.addSeparator();
        Menu.addAction(tr("기본값으로"), this, [Store] { Store({}); })->setEnabled(!Hidden.isEmpty());
        Menu.exec(Global);
    }
    void DocumentWorkspaceWidget::placeStartPage()
    {
        // 시작 페이지는 중앙 영역의 빈 자리 위젯이다(DockManager::setCentralPlaceholderWidget): 중앙 영역이
        // 비면 저절로 보인다. 여기서는 최근 항목만 새로 읽힌 것으로 맞춘다.
        if (!startPage_) return;
    }
    void DocumentWorkspaceWidget::showEvent(QShowEvent* Event)
    {
        QWidget::showEvent(Event);
        // The hidden viewer's dock and scroll area finish sizing after show.
        if (initialComicFitPending_)
            QMetaObject::invokeMethod(this, &DocumentWorkspaceWidget::fitInitialComicWindow, Qt::QueuedConnection);
    }
    void DocumentWorkspaceWidget::resizeEvent(QResizeEvent* Event)
    {
        QWidget::resizeEvent(Event);
        if (inHostPreview() && previewWide_ != previewToolsWide()) QMetaObject::invokeMethod(this, &DocumentWorkspaceWidget::syncPreviewTools, Qt::QueuedConnection);
        // The layout places the document area after this event; place the start page once it has.
        QMetaObject::invokeMethod(this, &DocumentWorkspaceWidget::placeStartPage, Qt::QueuedConnection);
    }
    void DocumentWorkspaceWidget::dragEnterEvent(QDragEnterEvent* Event)
    {
        if (!hosted_ && Event->mimeData()->hasUrls()) Event->acceptProposedAction();
    }
    void DocumentWorkspaceWidget::dropEvent(QDropEvent* Event)
    {
        if (hosted_ || !Event->mimeData()->hasUrls()) return;
        QStringList Rejected;
        for (const auto& Url : Event->mimeData()->urls()) {
            if (!Url.isLocalFile()) continue;
            // 폴더는 워크스페이스로 연다(MRE 와 다름: 바로 아래 파일을 열지 않는다).
            if (QFileInfo(Url.toLocalFile()).isDir()) { OpenWorkspace(Url.toLocalFile()); continue; }
            if (openByUser(Url.toLocalFile()).contains("error")) Rejected.append(Url.toLocalFile());
        }
        ShowShellError(Rejected.isEmpty() ? QString{} : tr("문서 한도 때문에 열지 못한 파일: %1").arg(Rejected.join(", ")));
        Event->acceptProposedAction();
    }
    void DocumentWorkspaceWidget::refreshProgress(const std::shared_ptr<Tab>& Tab)
    {
        if (!progressOverlay_ || !Tab || Tab != active()) return;
        if (Tab->progress_.kind_ != DocumentProgress::Kind::None) progressOverlay_->Update(Tab->progress_);
    }
    void DocumentWorkspaceWidget::finishProgress(const std::shared_ptr<Tab>& Tab, bool Success, const QString& Code)
    {
        if (Tab->progress_.kind_ == DocumentProgress::Kind::None) return;
        const auto Progress = std::exchange(Tab->progress_, {});
        if (!progressOverlay_ || Tab != active()) return;
        const bool Saving = Progress.kind_ == DocumentProgress::Kind::Save || Progress.kind_ == DocumentProgress::Kind::EpubSave;
        DocumentProgressResult Result; Result.success_ = Success;
        if (Success) Result.doneLabel_ = Saving ? tr("저장 완료") : tr("열기 완료");
        else if (Code.isEmpty()) { if (progressOverlay_->CurrentToken() == Progress.token_) progressOverlay_->Clear(); return; }
        else if (!Saving) {
            // 열기 실패는 문서 자리의 오류 화면과 같은 문장(오류 화면 표 — DescribeDocumentScreen). 코드는 자세히에만.
            const auto Screen = hc::ui::DescribeDocumentScreen(Code, Tab->path_);
            Result.failureSummary_ = tr("열기 실패 · %1").arg(Screen.description_.section(QRegularExpression(QStringLiteral("[.。]\\s")), 0, 0));
            Result.failureDetail_ = (Screen.description_ + ' ' + Screen.hint_).trimmed() + "\n" + Code;
        } else {
            Result.failureSummary_ = tr("저장 실패 · %1").arg(Message(Code).section(QRegularExpression(QStringLiteral("[.。]\\s")), 0, 0));
            Result.failureDetail_ = Message(Code) + "\n" + Code;
        }
        progressOverlay_->Finish(Progress.token_, Result);
    }
    void DocumentWorkspaceWidget::openStatusPicker(const QString& Id)
    {
        auto Tab=active();if(!Tab||Tab->loading_)return;
        auto* Field=statusBar_->findChild<QWidget*>("status."+Id);
        if(Field&&Field->isVisible())Tab->pane_->OpenStatusPicker(Id,Field);
        else Tab->pane_->RunStatusCommand(Id=="position"?QStringLiteral("text.goToLine"):Id=="page"?QStringLiteral("status.page"):Id=="zoom"?QStringLiteral("status.zoom"):Id);
    }
    void DocumentWorkspaceWidget::retire(std::shared_ptr<Tab> Tab, bool Discard, bool PreserveRecovery)
    {
        if(Discard && !PreserveRecovery)Tab->pane_->DiscardEpubRecovery();
        // Closing parks a reader's window with the keyboard still in it.
        if(active()==Tab)releaseFocusFrom(Tab);
        if(!Tab->pane_->RequestClose()){Tab->closeRequested_=true;return;}
        if(Tab->everReady_ && !Tab->loading_)recordRecent(Tab);
        if(editRequest_["documentId"]==Tab->id_)editRequest_={};
        // An EPUB keeps its edits in the EPUB draft (kept by PreserveRecovery); its session closes as discarded.
        const auto Disposition = PreserveRecovery && (hotExitReady_ || (Tab->viewer_.lock_ && !Discard)) && Tab->Dirty() && !Tab->pane_->IsEpub() ? CloseDisposition::PreserveSnapshot
            : Discard ? CloseDisposition::Discard : CloseDisposition::KeepChanges;
        if (!workspace_.Remove(Tab->id_.toStdString(), Disposition).HasValue()) return;
        const bool HadDocumentFocus = currentDock_ == Tab->dock_ && (Tab->dock_->isAncestorOf(QApplication::focusWidget()) || Tab->pane_->Owns(QApplication::focusWidget()));
        Tab->cancellation_->request_stop(); Tab->closed_ = true;
        if (Tab->largeTextPrompt_) Tab->largeTextPrompt_->reject();
        Tab->pane_->Cancel();
        // 옆 미리보기 · 문서 도크를 닫아 탭을 바로 없앤다. 지우기는 나중에(칸과 함께).
        if (auto* Preview = Tab->previewDock_.data()) { Tab->previewDock_.clear(); Preview->toggleView(false); Preview->deleteLater(); }
        const bool WasCurrent = currentDock_ == Tab->dock_;
        Tab->dock_->toggleView(false); Tab->dock_->deleteLater();
        Tab->pane_->deleteLater(); std::erase(documents_, Tab);
        if (WasCurrent) { currentDock_.clear(); pickCurrentDocument(); }
        // 도크가 다음 탭을 표시한 뒤 그 문서의 입력 영역에 키보드 포커스를 넘긴다.
        if (HadDocumentFocus) {
            if (const auto Next = active(); Next && !Next->loading_) Next->pane_->Focus();
        }
        if(!Tab->temporarySource_.isEmpty())QFile::remove(Tab->temporarySource_);
        if (!PreserveRecovery) { Tab->recoveryText_->Cancel(); cleanupRecovery(Tab, Tab->Revision()); }
    }
    void DocumentWorkspaceWidget::closeTab(int Index)
    {
        if (hotExitClosing_ || closePromptActive_ || Index < 0 || Index >= int(documents_.size())) return;
        auto Target = documents_[Index];
        Target->closeRequested_ = true;
        if(Target->pane_->IsProcessDocument()&&!Target->pane_->CanEditEpub()){
            if(active()==Target)releaseFocusFrom(Target);
            if(!Target->pane_->RequestClose())return;
        }
        if (Target->choosingSavePath_ || Target->saving_ || Target->composingSave_ || Target->comparingText_ || !Target->pendingToken_.isEmpty() || Target->checkpointing_ || Target->pane_->IsEditing()
            || (Target->pane_->ViewId() != "image" && Target->pane_->IsBusy())) return;
        Target->closeRequested_ = false;
        if (Target->Dirty()) {
            // The modal prompt pumps events; preview reports can request another close meanwhile.
            const QScopedValueRollback PromptGuard(closePromptActive_,true);
            const int Choice = closePrompt_ ? closePrompt_(Target->id_) : int(hc::ui::MessageDialog::question(this, tr("변경 내용 저장"),
                tr("변경 내용을 저장하시겠습니까?"), QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel));
            if (Choice != QMessageBox::Save && Choice != QMessageBox::Discard) { closingWorkspace_ = false; return; }
            if (Choice == QMessageBox::Save) {
                activate(Target); Target->closeAfterSave_ = true; findChild<QAction*>(Target->pane_->CanEditEpub() && !Target->originalSave_?"saveDocumentAs":"saveDocument")->trigger(); return;
            }
        }
        if (Target->archiveUpdating_) return;
        if (Target->archivePending_) {
            const QScopedValueRollback PromptGuard(closePromptActive_, true);
            const auto Choice = hc::ui::MessageDialog::question(this, tr("압축 파일 갱신"),
                tr("임시 파일에 저장한 변경 내용을 압축 파일에 반영하시겠습니까?\n아니요를 선택하면 저장한 임시 편집본을 버립니다."),
                QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, QMessageBox::Yes);
            if (Choice == QMessageBox::Cancel) { closingWorkspace_ = false; return; }
            Target->pane_->SetReadOnly(true); Target->archiveUpdating_ = true; Target->archiveDiscard_ = Choice == QMessageBox::No;
            update(); return;
        }
        retire(Target, true); update();
    }
    QJsonObject DocumentWorkspaceWidget::clipboard(const std::shared_ptr<Tab>& Tab, const QString& Mode)
    {
        if (!clipboardBroker_ || !clipboardRequest_.isEmpty() || !Tab || (Mode != "copy" && Tab->pane_->IsReadOnly())
            || (Mode != "copy" && Mode != "cut" && Mode != "paste")) return Error("document-clipboard-unavailable");
        if (Tab->pane_->ViewId() != "text" && Mode != "copy") return Error("document-clipboard-view-unavailable");
        clipboardSelection_=Tab->pane_->CaptureSelection();
        if(clipboardSelection_.isEmpty())return Error("document-clipboard-view-unavailable");
        const auto Text=clipboardSelection_["text"].toString();
        if (Text.toUtf8().size() > 64 * 1024) return Error("document-clipboard-budget");
        clipboardRequest_ = {{"token", QUuid::createUuid().toString(QUuid::Id128)}, {"mode", Mode},
            {"documentId", Tab->id_}, {"generation", QString::number(Tab->Revision())}, {"text", Text},
            {"mime", clipboardSelection_["mime"]}, {"bytes", clipboardSelection_["bytes"]}};
        return {{"accepted", true}};
    }
    bool DocumentWorkspaceWidget::handlePopupCaptionClick(QObject* Watched, QMouseEvent* Event)
    {
        if (Event->button() != Qt::LeftButton || !isWindow() || !isVisible()) return false;
        auto* Popup = QApplication::activePopupWidget();
        auto* Receiver = qobject_cast<QWidget*>(Watched);
        if (!Popup || !Receiver || Receiver->window() != Popup) return false;

        auto* RootPopup = Popup;
        auto* Owner = Popup->parentWidget();
        while (Owner && Owner != this) {
            if (Owner->windowType() == Qt::Popup) {
                if (Owner->isVisible()) RootPopup = Owner;
            }
            else if (Owner->isWindow()) return false;
            Owner = Owner->parentWidget();
        }
        if (Owner != this) return false;

        const bool Release = Event->type() == QEvent::MouseButtonRelease;
        const auto PressedPopup = std::exchange(captionClosePopup_, {});
        if (Release && PressedPopup != Popup) return false;
        const auto Global = Event->globalPosition().toPoint();
        bool OverClose = false;
        POINT Point{};
        const auto Native = reinterpret_cast<HWND>(internalWinId());
        if (Native && GetCursorPos(&Point) && GetAncestor(WindowFromPoint(Point), GA_ROOT) == Native
            && !Popup->rect().contains(Popup->mapFromGlobal(Global))) {
            // The native hit result accounts for DPI, maximization and resize borders.
            const auto Hit = SendMessageW(Native, WM_NCHITTEST, 0, MAKELPARAM(Point.x, Point.y));
            if (auto* Chrome = findChild<QWidget*>("documentWindowChrome", Qt::FindDirectChildrenOnly)) {
                auto* Button = Chrome->findChild<QWidget*>("fm.window.close", Qt::FindDirectChildrenOnly);
                OverClose = Hit == HTCLIENT && Button && Button->isVisible() && Button->isEnabled()
                    && Button->rect().contains(Button->mapFromGlobal(Global));
            } else {
                OverClose = Hit == HTCLOSE;
            }
        }
        if (!Release) {
            if (!OverClose) return false;
            // Qt sends the press to the popup. Keep its mouse grab through release
            // so this click can complete even on the native close button.
            captionClosePopup_ = Popup;
        } else {
            RootPopup->close();
            if (OverClose) QMetaObject::invokeMethod(this, &QWidget::close, Qt::QueuedConnection);
        }
        return true;
    }

    // 목록에서 넘어온 첫 클릭 뒤에 HC 가 키 입력을 이 창으로 넘긴다. 그때 포커스를 문서로 옮기면
    // 찾기 칸을 눌러도 글자가 문서로 간다.
    QWidget* DocumentWorkspaceWidget::clickedInput() const
    {
        constexpr qint64 EntryMs = 1000;
        if (!inHostPreview() || !clicked_ || !clickedAt_.isValid() || clickedAt_.hasExpired(EntryMs)) return nullptr;
        for (auto* Widget = clicked_.data(); Widget && Widget != this; Widget = Widget->parentWidget()) {
            if (!Widget->isEnabled() || !(Widget->focusPolicy() & Qt::ClickFocus)) continue;
            while (Widget->focusProxy()) Widget = Widget->focusProxy();
            return Widget->isVisible() && isAncestorOf(Widget) ? Widget : nullptr;
        }
        return nullptr;
    }
    bool DocumentWorkspaceWidget::nativeEventFilter(const QByteArray& Type, void* Message, qintptr* Result)
    {
        // 편집기나 웹 자식 창이 단축키를 먼저 쓰면 Qt 키 이벤트까지 오지 않는다.
        if (!panelBar_ || (Type != "windows_generic_MSG" && Type != "windows_dispatcher_MSG")) return false;
        const auto* Key = static_cast<MSG*>(Message);
        // Qt 창은 단축키 라우터가 처리한다. 네이티브 자식이 메시지를 소비할 때만 여기서 본다.
        if ((Key->message == WM_KEYDOWN || Key->message == WM_SYSKEYDOWN) && Key->hwnd == GetFocus()
            && !QWidget::find(WId(Key->hwnd)) && Key->wParam != VK_TAB && Key->wParam != VK_ESCAPE) {
            auto* Focus = QApplication::focusWidget();
            const auto Tab = active();
            if (Tab && Tab->pane_ && Tab->pane_->HasBook() && Focus && IsChild(HWND(winId()), Key->hwnd)) {
                Qt::KeyboardModifiers Mods;
                if (GetKeyState(VK_CONTROL) & 0x8000) Mods |= Qt::ControlModifier;
                if (GetKeyState(VK_MENU) & 0x8000) Mods |= Qt::AltModifier;
                if (GetKeyState(VK_SHIFT) & 0x8000) Mods |= Qt::ShiftModifier;
                if ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) Mods |= Qt::MetaModifier;
                const int Vk = int(Key->wParam);
                int Code = 0;
                if (Vk >= VK_LEFT && Vk <= VK_DOWN) Code = Qt::Key_Left + Vk - VK_LEFT;
                else if (Vk >= VK_F1 && Vk <= VK_F24) Code = Qt::Key_F1 + Vk - VK_F1;
                else if (Vk == VK_OEM_3) Code = Qt::Key_QuoteLeft;
                else if ((Vk >= '0' && Vk <= '9') || (Vk >= 'A' && Vk <= 'Z')) Code = Vk;
                QKeyEvent Press(QEvent::KeyPress, Code, Mods, {}, (Key->lParam & (1LL << 30)) != 0);
                if (Code && !(Vk == 'W' && Mods == Qt::ControlModifier) && shortcutRouter_->NativeFallback(Focus, &Press)) {
                    if (Result) *Result = 0;
                    return true;
                }
            }
        }
        if (Key->message != WM_KEYDOWN || (Key->wParam != VK_TAB && Key->wParam != 'W')
            || !(GetKeyState(VK_CONTROL) & 0x8000) || (GetKeyState(VK_MENU) & 0x8000)
            || ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000)) return false;
        const bool Shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if ((Shift && Key->wParam == 'W') || QApplication::activePopupWidget() || QApplication::activeModalWidget()
            || (preferences_ && preferences_->isVisible())) return false;
        auto* Focus = QApplication::focusWidget();
        if (!Focus || (Focus != this && !isAncestorOf(Focus)) || Key->hwnd != GetFocus()) return false;
        if (!(Key->lParam & (1LL << 30))) {
            panelKeyStep_ = Key->wParam == 'W' ? 2 : Shift ? -1 : 1;
            ++panelKeySerial_;
            emit StateChanged();
        }
        if (Result) *Result = 0;
        return true;
    }

    bool DocumentWorkspaceWidget::eventFilter(QObject* Watched, QEvent* Event)
    {
        if (Event->type() == QEvent::MouseButtonPress && inHostPreview())
            if (auto* Widget = qobject_cast<QWidget*>(Watched); Widget && isAncestorOf(Widget)) {
                // 누름은 받지 않은 위젯에서 부모로 올라간다. 처음 받은 위젯이 누른 곳이다.
                const auto* Mouse = static_cast<QMouseEvent*>(Event);
                if (!clicked_ || !clickedAt_.isValid() || clickedStamp_ != Mouse->timestamp()) { clicked_ = Widget; clickedStamp_ = Mouse->timestamp(); clickedAt_.start(); }
            }
        // 요청은 단추를 뗀 뒤에 온다. 오래 누르고 있던 클릭도 뗀 때부터 센다.
        if (Event->type() == QEvent::MouseButtonRelease && clicked_ && inHostPreview()) clickedAt_.start();
        // 간결 보기는 본문 이동과 선택·복사만 제공한다. 숨은 작업 공간 명령이
        // 편집기·주석 도구나 찾기 패널을 다시 열지 않게 한다.
        if (!panelBar_ && property("hc.compactPreview").toBool()) {
            if (Event->type() == QEvent::Shortcut || Event->type() == QEvent::ContextMenu) {
                for (auto* Owner = Watched; Owner; Owner = Owner->parent())
                    if (Owner == this) return true;
            }
            if (Event->type() == QEvent::KeyPress || Event->type() == QEvent::ShortcutOverride) {
                auto* Key = static_cast<QKeyEvent*>(Event);
                auto* Widget = qobject_cast<QWidget*>(Watched);
                if (Widget && (Widget == this || isAncestorOf(Widget)) && (Key->modifiers() & Qt::ControlModifier)
                    && (Key->key() == Qt::Key_S || Key->key() == Qt::Key_F || Key->key() == Qt::Key_O
                        || Key->key() == Qt::Key_H || Key->key() == Qt::Key_N)) {
                    Key->accept();
                    return true;
                }
            }
        }
        if (Event->type() == QEvent::Hide && Watched == captionClosePopup_) captionClosePopup_.clear();
        if ((Event->type() == QEvent::MouseButtonPress || Event->type() == QEvent::MouseButtonRelease)
            && handlePopupCaptionClick(Watched, static_cast<QMouseEvent*>(Event))) return true;
        if (readingFullscreenDocks_ && Event->type() == QEvent::ShowToParent) {
            auto* Widget = qobject_cast<QWidget*>(Watched);
            const auto Name = Widget ? Widget->objectName() : QString{};
            // Tools may reopen during a layout refresh or via a shortcut. Match their role
            // so docks created after fullscreen entry are covered as well.
            auto* ActiveArea = currentDock_ ? currentDock_->dockArea() : nullptr;
            if (auto* Area = qobject_cast<fm::dock::DockArea*>(Widget);
                Area && Area->dockContainer() == docks_->dockContainer() && Area != ActiveArea) {
                hideReadingFullscreenWidget(Area);
            } else if (Name == QLatin1String("fmDockSplitter") && docks_->dockContainer()->isAncestorOf(Widget)
                && !Widget->isAncestorOf(ActiveArea)) {
                hideReadingFullscreenWidget(Widget);
            } else if (Name == QLatin1String("fmDockAreaTitleBar") || Name.startsWith(QLatin1String("fmDockSideBar"))) {
                auto* Area = qobject_cast<fm::dock::DockArea*>(Widget->parentWidget());
                if (Widget->parentWidget() == docks_ || (Area && Area->dockContainer() == docks_->dockContainer()))
                    hideReadingFullscreenWidget(Widget);
            } else if (Name == QLatin1String("fmDockAutoHideFlyout") && Widget->parentWidget() == docks_) {
                Widget->hide();
                // expandAutoHide updates its state after showing the flyout.
                QTimer::singleShot(0, this, [this] { if (readingFullscreenDocks_) docks_->expandAutoHide(nullptr); });
            }
        }
        if (Event->type() == QEvent::ShortcutOverride || Event->type() == QEvent::KeyPress) {
            auto* Key = static_cast<QKeyEvent*>(Event);
            auto* Widget = qobject_cast<QWidget*>(Watched);
            // 문서 호스트의 탭을 바꾼다. 별도 프로세스이므로 키를 그대로 보내지 않고 정해진 동작만 알린다.
            if (panelBar_ && Widget && (Widget == this || isAncestorOf(Widget))
                && !QApplication::activePopupWidget() && !QApplication::activeModalWidget()
                && !(preferences_ && preferences_->isVisible())
                && (Key->modifiers() == Qt::ControlModifier || Key->modifiers() == (Qt::ControlModifier | Qt::ShiftModifier))
                && (Key->key() == Qt::Key_Tab || Key->key() == Qt::Key_Backtab
                    || (Key->key() == Qt::Key_W && Key->modifiers() == Qt::ControlModifier))) {
                if (Event->type() == QEvent::KeyPress && !Key->isAutoRepeat()) {
                    panelKeyStep_ = Key->key() == Qt::Key_W ? 2 : Key->modifiers().testFlag(Qt::ShiftModifier) ? -1 : 1;
                    ++panelKeySerial_;
                    emit StateChanged();
                }
                Event->accept(); return true;
            }
            if (Key->key() == Qt::Key_Escape && Key->modifiers() == Qt::NoModifier && !Key->isAutoRepeat()
                && !QApplication::activePopupWidget() && !QApplication::activeModalWidget()
                && !(preferences_ && preferences_->isVisible())
                && Widget && (Widget == this || isAncestorOf(Widget))) {
                const auto Tab = active();
                if (Tab && Tab->pane_->Video() && Tab->pane_->Video()->Fullscreen()) {
                    if (Event->type() == QEvent::KeyPress) Tab->pane_->Video()->ExitFullscreen();
                    Event->accept(); return true;
                }
                auto* Text = Tab && Tab->pane_->ViewId() == "text" ? Tab->pane_->findChild<QTextView*>() : nullptr;
                // Reserve ESC before Qt's window shortcut can close the viewer.
                // Search takes precedence even when focus has returned to the document.
                if (Text && Text->IsFindBarVisible()) {
                    if (Event->type() == QEvent::KeyPress) Text->hideFindBar();
                    Event->accept(); return true;
                }
                if (panelBar_) {
                    if (Event->type() == QEvent::KeyPress) {
                        panelKeyStep_ = 0;
                        ++panelKeySerial_;
                        emit StateChanged();
                    }
                    Event->accept(); return true;
                }
                if (hosted_ && closeViewerOnEscape_ && Event->type() == QEvent::KeyPress) {
                    escapeViewer(); return true;
                }
            }
        }
        if (Watched == qApp && Event->type() == QEvent::DynamicPropertyChange
            && static_cast<QDynamicPropertyChangeEvent*>(Event)->propertyName() == "documentSettingsError")
            ShowShellError(qApp->property("documentSettingsError").toString());
        if (clipboardBroker_ && Event->type() == QEvent::KeyPress) {
            auto* Key = static_cast<QKeyEvent*>(Event); QString Mode;
            if (Key->matches(QKeySequence::Copy)) Mode = "copy"; if (Key->matches(QKeySequence::Cut)) Mode = "cut"; if (Key->matches(QKeySequence::Paste)) Mode = "paste";
            if (!Mode.isEmpty()) { for (const auto& Tab : documents_) if (Tab->pane_->InputWidget()==Watched || (qobject_cast<QWidget*>(Watched)&&Tab->pane_->InputWidget()&&Tab->pane_->InputWidget()->isAncestorOf(qobject_cast<QWidget*>(Watched)))) {clipboard(Tab,Mode);return true;} }
        }
        return QWidget::eventFilter(Watched, Event);
    }


    void DocumentWorkspaceWidget::ShowRecoveryManager(const QString& Filter)
    {
        if (hotExitClosing_) return;
        if (auto* Open = qobject_cast<RecoveryManagerDialog*>(recoveryManager_.data())) {
            if (!Filter.isEmpty()) Open->SetFilter(Filter);
            Open->Reload(); Open->raise(); Open->activateWindow(); return;
        }
        RecoveryManagerDialog::Hooks Hooks;
        Hooks.profile_ = viewerSessions_ ? viewerRecovery::Profile : qApp->property("documentRecoveryProfile").toString();
        // This window's own documents are in use even before the next session publication says so.
        Hooks.inUse_ = [this](const recovery::Item& Entry) {
            if (Entry.kind_ == recovery::Kind::Epub) {
                for (const auto& Tab : documents_)
                    if (Tab->pane_->IsEpub() && QFileInfo(Tab->pane_->EpubDraftPath()).fileName() == QFileInfo(Entry.path_).fileName()) return true;
                return false;
            }
            return Entry.kind_ != recovery::Kind::Archive && find(Entry.key_) != nullptr;
        };
        Hooks.open_ = [this](const recovery::Item& Entry) -> QString {
            QJsonObject Reply;
            if (Entry.kind_ == recovery::Kind::Epub) Reply = openEpubRecovery(Entry.path_);
            else if (Entry.kind_ == recovery::Kind::Archive) Reply = OpenArchiveDraftCopy(Entry.key_);
            else {
                // Hold the writing window's session while the copy is open here, so HotExit cannot reopen it twice.
                std::shared_ptr<QLockFile> Lease;
                if (!Entry.owner_.isEmpty()) {
                    Lease = std::make_shared<QLockFile>(recovery_->SessionLockPath(Entry.owner_)); Lease->setStaleLockTime(0);
                    if (!Lease->tryLock()) return tr("다른 창에서 사용 중입니다.");
                }
                Reply = Handle({{"action", "recover"}, {"path", Entry.path_}});
                if (!Reply.contains("error") && Lease) manualRecoveryLocks_.push_back(std::move(Lease));
            }
            return Reply.contains("error") ? Message(Reply["error"].toString()) : QString{};
        };
        auto* Dialog = new RecoveryManagerDialog(recoveryRoot_, recovery::PolicyFrom(appliedPreferences_), std::move(Hooks),
            preferences_ ? static_cast<QWidget*>(preferences_.data()) : this);
        Dialog->setAttribute(Qt::WA_DeleteOnClose); recoveryManager_ = Dialog;
        if (!Filter.isEmpty()) Dialog->SetFilter(Filter);
        connect(Dialog, &RecoveryManagerDialog::SettingsRequested, this, [this] {
            showPreferences(); if (preferences_) preferences_->ShowPage("recovery");
        });
        Dialog->open();
    }
    bool DocumentWorkspaceWidget::hotExitEnabled() const
    {
        const auto Text = appliedPreferences_["documentViews"].toObject()["textView"].toObject();
        if (hosted_) return viewerSessions_ && Text["hotExitEnabled"].toBool(true);
        return Text["hotExitPolicyVersion"].toInt() == 1 && Text["hotExitEnabled"].toBool(true);
    }
    bool DocumentWorkspaceWidget::sessionPublishing() const
    {
        return !hosted_ && (hotExitEnabled() || !restoredOriginals_.empty() || PreferenceValue(appliedPreferences_, "textView/recoveryEnabled").toBool());
    }
    void DocumentWorkspaceWidget::nextEpubRestore()
    {
        if (epubRestoreBusy_ || epubRestoreQueue_.isEmpty() || closingWorkspace_ || hosted_) return;
        epubRestoreBusy_ = true;
        const auto Item = epubRestoreQueue_.takeFirst();
        const auto Root = EpubSourceEditor::RecoveryDirectory();
        // The session names a file inside the draft folder; nothing else is followed.
        const auto Draft = QDir(Root).filePath(QFileInfo(Item["draft"].toString()).fileName());
        const auto Path = Item["path"].toString();
        ++recoveryWorkers_;
        auto* Watcher = new QFutureWatcher<EpubRestoreFacts>(this);
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Item, Draft, Path] {
            const auto Facts = Watcher->result(); Watcher->deleteLater(); --recoveryWorkers_;
            const auto Next = [this] { epubRestoreBusy_ = false; QTimer::singleShot(0, this, [this] { nextEpubRestore(); }); update(); };
            const auto OpenCurrent = [this, Item, Path] {
                if (!QFileInfo::exists(Path)) return;
                if (Item["mode"].toString() == "edit") OpenForEpubEdit(Path, Item["locator"].toString(), Item["chapter"].toInt(-1));
                else open(Path, false, {}, false);
            };
            if (!Facts.error_.isEmpty()) {
                ShowShellError(tr("EPUB 편집 초안을 읽지 못해 파일만 엽니다: %1 · 초안 파일은 유지합니다.").arg(Facts.error_));
                OpenCurrent(); Next(); return;
            }
            // Unchanged on disk: open as if A were reopened, with the edits applied from the draft (A itself untouched).
            if (!Facts.sourceChanged_) {
                const auto Reply = OpenForEpubEdit(Path, Item["locator"].toString(), Item["chapter"].toInt(-1), {}, -1, Draft);
                if (Reply.contains("error")) ShowShellError(Message(Reply["error"].toString()));
                Next(); return;
            }
            auto* Dialog = new EpubRestoreConflictDialog(Facts, this);
            connect(Dialog, &EpubRestoreConflictDialog::Chosen, this, [this, Draft, OpenCurrent, Next](int Choice) {
                if (Choice == EpubRestoreConflictDialog::OpenEditsAsCopy) {
                    const auto Reply = openEpubRecovery(Draft);
                    if (Reply.contains("error")) ShowShellError(Message(Reply["error"].toString()));
                } else if (Choice == EpubRestoreConflictDialog::OpenCurrent) OpenCurrent();
                else if (Choice == EpubRestoreConflictDialog::DiscardDraft) {
                    (void)QtConcurrent::run([Root = EpubSourceEditor::RecoveryDirectory(), Draft] { epub::DraftStore::Remove(Root, Draft); });
                    OpenCurrent();
                }
                Next();
            });
            Dialog->open();
        });
        Watcher->setFuture(QtConcurrent::run([Root, Draft, Path] { return GatherEpubRestoreFacts(Root, Draft, Path); }));
    }
    bool DocumentWorkspaceWidget::hotExitEpub(const std::shared_ptr<Tab>& Tab) const
    {
        // A real local EPUB: edits live in the EPUB draft store (D9). Copies and provider items keep asking.
        return !hosted_ && Tab->pane_->IsEpub() && !Tab->loading_ && Tab->originalAuthority_ && Tab->temporarySource_.isEmpty()
            && !Tab->hostSlot_ && !Tab->broker_ && Tab->sourceToken_.isEmpty() && QFileInfo(Tab->path_).isAbsolute()
            && (!Tab->Dirty() || (Tab->pane_->IsEpubEditing() && Tab->pane_->EpubDraftEnabled()));
    }
    bool DocumentWorkspaceWidget::hotExitPdf(const std::shared_ptr<Tab>& Tab) const
    {
        return !hosted_ && Tab->pane_->ViewId() == "pdf" && !Tab->loading_ && Tab->originalAuthority_ && Tab->temporarySource_.isEmpty()
            && !Tab->hostSlot_ && !Tab->broker_ && Tab->sourceToken_.isEmpty() && QFileInfo(Tab->path_).isAbsolute()
            && !Tab->pane_->IsBusy();
    }
    bool DocumentWorkspaceWidget::hotExitEligible(const std::shared_ptr<Tab>& Tab) const
    {
        return !hosted_ && !Tab->hostSlot_ && !Tab->broker_ && Tab->sourceToken_.isEmpty()
            && (Tab->originalAuthority_ || !Tab->temporarySource_.isEmpty())
            && Tab->pane_->ViewId() == "text" && !Tab->loading_ && !Tab->navigating_
            && !Tab->pane_->ViewState()["partial"].toBool();
    }
    void DocumentWorkspaceWidget::cancelHotExitClose(const QString& Error)
    {
        if (hotExitProgress_) { hotExitProgress_->reset(); hotExitProgress_->deleteLater(); hotExitProgress_.clear(); }
        ++hotExitCloseEpoch_; hotExitClosing_ = false; closingWorkspace_ = false; hotExitDiscard_.clear();
        menu_->setEnabled(true); toolbar_->setEnabled(true);
        for (const auto& Tab : documents_) Tab->pane_->setEnabled(true);
        if (!Error.isEmpty()) ShowShellError(tr("복구 사본을 보존하지 못했습니다. 창을 닫지 않았습니다. 다시 닫아 재시도하거나 문서를 저장하십시오.\n%1").arg(Error));
        update();
    }
    bool DocumentWorkspaceWidget::requestHotExitClose()
    {
        if (searchPanel_ && searchPanel_->Busy()) { ShowShellError(tr("파일 바꾸기가 진행 중입니다. 완료하거나 중지한 뒤 닫으십시오.")); return false; }
        if (!hotExitClosing_) { ++hotExitCloseEpoch_; QGuiApplication::inputMethod()->commit(); hotExitClosing_ = true; closingWorkspace_ = true; }
        // D9: an edited EPUB writes its final draft and editor workspace first; IsIdle() waits for that write.
        const bool FlushWorkspaces = std::exchange(epubFlushEpoch_, hotExitCloseEpoch_) != hotExitCloseEpoch_;
        for (const auto& Tab : documents_) if (hotExitEpub(Tab) && !hotExitDiscard_.contains(Tab->id_)) {
            if (Tab->Dirty()) Tab->pane_->CheckpointEpub();
            if (FlushWorkspaces) Tab->pane_->FlushEpubWorkspace();
        }
        if (!IsIdle() || hotExitPublishing_) return false;
        for (const auto& Tab : documents_) {
            if (!Tab->Dirty() || hotExitDiscard_.contains(Tab->id_)) continue;
            QByteArray Bytes;
            if (hotExitEligible(Tab) && Tab->pane_->CaptureTextRecovery(Bytes, false)) continue;
            if (hotExitEpub(Tab) && Tab->pane_->EpubDraftCurrent() && !Tab->pane_->EpubDraftPath().isEmpty()) continue;
            if (hotExitPdf(Tab)) continue;
            const QScopedValueRollback Guard(closePromptActive_, true);
            const int Choice = closePrompt_ ? closePrompt_(Tab->id_) : int(hc::ui::MessageDialog::question(this,
                tr("변경 내용 저장"), tr("이 문서는 HotExit로 보존할 수 없습니다. 변경 내용을 저장하시겠습니까?"),
                QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel));
            if (Choice == QMessageBox::Discard) { hotExitDiscard_.append(Tab->id_); continue; }
            if (Choice == QMessageBox::Save) {
                activate(Tab); findChild<QAction*>(Tab->originalSave_ ? "saveDocument" : "saveDocumentAs")->trigger();
                if (!Tab->saving_ && !Tab->choosingSavePath_ && !Tab->composingSave_) cancelHotExitClose();
                return false;
            }
            cancelHotExitClose(); return false;
        }
        menu_->setEnabled(false); toolbar_->setEnabled(false);
        for (const auto& Tab : documents_) Tab->pane_->setEnabled(false);
        if (!hotExitProgress_) {
            hotExitProgress_ = new QProgressDialog(tr("변경 내용을 보존한 뒤 창을 닫습니다."), tr("종료 취소"), 0, 0, this);
            hc::ui::InstallDialogOutline(hotExitProgress_);
            hotExitProgress_->setWindowTitle(tr("편집 내용 보존")); hotExitProgress_->setWindowModality(Qt::WindowModal);
            hotExitProgress_->setMinimumDuration(500); hotExitProgress_->setAutoClose(false); hotExitProgress_->setValue(0);
            connect(hotExitProgress_, &QProgressDialog::canceled, this, [this] { cancelHotExitClose(); });
        }
        publishHotExitSession(true); update(); return false;
    }
    void DocumentWorkspaceWidget::publishHotExitSession(bool Closing)
    {
        if (hotExitPublishing_ || !IsIdle() || (!Closing && !sessionPublishing())) return;
        // The closing session is final. The recovery timer still runs until the emptied window is gone and
        // would replace it with a session without documents, so the next start would reopen nothing.
        if (!Closing && hotExitReady_) return;
        if (!hotExitLock_) { if (Closing) cancelHotExitClose(tr("복구 폴더 잠금을 얻지 못했습니다.")); return; }
        const bool Periodic = PreferenceValue(appliedPreferences_, "textView/recoveryEnabled").toBool();
        if (!Closing && !Periodic && restoredOriginals_.empty()) return;
        if (std::any_of(documents_.begin(), documents_.end(), [](const auto& Tab) { return Tab->hotExitRestore_ && (!Tab->everReady_ || !Tab->error_.isEmpty()); })) {
            if (Closing) cancelHotExitClose(tr("복원에 실패한 문서를 먼저 확인하십시오. 기존 사본은 유지합니다.")); return;
        }
        QJsonArray Items; std::vector<RecoverySnapshot> Captures;
        const bool RestoreClean = PreferenceValue(appliedPreferences_, "textView/restoreCleanDocuments").toBool();
        for (const auto& Tab : documents_) {
            if (hotExitDiscard_.contains(Tab->id_)) continue;
            // 만화책은 마지막으로 연 권의 경로만 복원한다. 쪽 위치는 읽기 기록에서 복원한다.
            if (Tab->input_.book_) {
                if (RestoreClean && !hosted_ && !Tab->loading_ && Tab->everReady_ && !Tab->Dirty()
                    && (Tab->originalAuthority_ || Tab->IsLocalVolume()) && Tab->temporarySource_.isEmpty() && !Tab->recovered_
                    && !qApp->property("privateReading").toBool() && !Tab->pane_->ViewState()["reading"].toObject()["private"].toBool())
                    Items.append(QJsonObject{{"documentId", Tab->id_}, {"kind", "comic"}, {"path", Tab->path_}});
                continue;
            }
            // D9: the EPUB itself plus its draft; the draft is the preserved edit, the original stays untouched.
            if (hotExitEpub(Tab)) {
                if (!Tab->Dirty() && !RestoreClean) continue;
                if (Tab->Dirty() && (!Tab->pane_->EpubDraftCurrent() || Tab->pane_->EpubDraftPath().isEmpty())) {
                    if (Closing) { cancelHotExitClose(tr("EPUB 편집 초안을 아직 쓰지 못했습니다. 잠시 후 다시 닫으십시오.")); return; }
                    continue;
                }
                const auto Reader = Tab->pane_->ViewState()["epub"].toObject();
                QJsonObject Item{{"documentId", Tab->id_}, {"path", Tab->path_}, {"kind", "epub"}, {"mode", Tab->pane_->IsEpubEditing() ? "edit" : "read"},
                    {"locator", Reader["locator"].toString()}, {"chapter", Reader["chapterIndex"].toInt(-1)}};
                if (Tab->Dirty()) Item["draft"] = QFileInfo(Tab->pane_->EpubDraftPath()).fileName();
                Items.append(Item); continue;
            }
            // D10: the annotated PDF as one snapshot, reattached on restore when the original is unchanged.
            if (hotExitPdf(Tab)) {
                QJsonObject Item{{"documentId", Tab->id_}, {"path", Tab->path_}, {"kind", "pdf"}, {"position", Tab->pane_->PdfPosition()}};
                if (Tab->Dirty()) {
                    Item["baselineSha256"] = QString::fromLatin1(Tab->input_.hash_.toHex());
                    if (Closing) {
                        Tab->session_->AdvanceRecoveryRevision();
                        RecoverySnapshot Capture; Capture.document_ = Tab->session_->Snapshot(); Capture.viewId_ = "pdf";
                        Capture.bytes_ = Tab->session_->Text(); Capture.ownerWindow_ = workspaceId_.toStdString();
                        Captures.push_back(std::move(Capture));
                    } else {
                        const auto& Receipt = Tab->checkpointReceipt_;
                        if (!Receipt || Receipt->viewId_ != "pdf" || Receipt->document_.generation_ != Tab->session_->Snapshot().generation_
                            || Receipt->document_.revision_ != Tab->Revision()) return;
                        Item["snapshot"] = QFileInfo(QString::fromStdString(Receipt->snapshotPath_)).fileName();
                        Item["sha256"] = QString::fromStdString(Receipt->checksum_);
                        Item["generation"] = QString::number(Receipt->document_.generation_);
                        Item["revision"] = QString::number(Receipt->document_.revision_);
                    }
                } else if (!RestoreClean) continue;
                Items.append(Item); continue;
            }
            if (!hotExitEligible(Tab)) continue;
            const auto Native = Tab->session_->NativeText();
            QByteArray Bytes; auto Text = Tab->pane_->CaptureTextRecovery(Bytes, Closing && Tab->Dirty() && !Native);
            if (!Text) { if (Closing && Tab->Dirty()) { cancelHotExitClose(tr("완전한 텍스트를 읽을 수 없습니다.")); return; } continue; }
            QJsonObject Item{{"documentId", Tab->id_}, {"path", Tab->temporarySource_.isEmpty() ? Tab->path_ : QString{}}};
            if (Tab->Dirty()) {

                if (Closing) {
                    // Caret/encoding are part of the final capture even without another content edit.
                    Tab->session_->AdvanceRecoveryRevision();
                    RecoverySnapshot Capture; Capture.document_ = Tab->session_->Snapshot(); Capture.text_ = Text;
                    Capture.bytes_ = Bytes.toStdString(); Capture.ownerWindow_ = workspaceId_.toStdString();
                    if (Native) passRecoveryText(Tab, Capture);
                    Capture.text_->untitled_ = !Tab->temporarySource_.isEmpty(); Capture.text_->untitledNumber_ = Tab->untitledNumber_;
                    Capture.text_->baselineSha256_ = Capture.text_->untitled_ ? std::string{} : Tab->input_.hash_.toHex().toStdString();
                    if (Capture.text_->untitled_) Capture.document_.source_.localPath_.clear();
                    Captures.push_back(std::move(Capture));
                } else {
                    const auto& Receipt = Tab->checkpointReceipt_;
                    if (!Receipt || !Receipt->text_ || Receipt->document_.generation_ != Tab->session_->Snapshot().generation_
                        || Receipt->document_.revision_ != Tab->Revision()) return;
                    Item["snapshot"] = QFileInfo(QString::fromStdString(Receipt->snapshotPath_)).fileName();
                    Item["sha256"] = QString::fromStdString(Receipt->checksum_);
                    Item["generation"] = QString::number(Receipt->document_.generation_);
                    Item["revision"] = QString::number(Receipt->document_.revision_);
                }
            } else if (!PreferenceValue(appliedPreferences_, "textView/restoreCleanDocuments").toBool() || !Tab->temporarySource_.isEmpty()) continue;
            Item["position"] = QJsonObject{{"anchor", double(Text->anchor_)}, {"caret", double(Text->caret_)}, {"firstLine", double(Text->firstLine_)},
                {"firstSubLine", double(Text->firstSubLine_)}, {"xOffset", double(Text->xOffset_)}};
            Items.append(Item);
        }
        QJsonObject Manifest{{"profileId", qApp->property("documentRecoveryProfile").toString()}, {"documents", Items}, {"activeDocumentId", active() ? active()->id_ : QString{}},
            {"geometry", QString::fromLatin1(saveGeometry().toBase64())}, {"cleanShutdown", Closing}};
        // 워크스페이스 창은 그 루트에 다시 묶인다(문서는 HotExit 가 되살리고, 워크스페이스 상태는 탐색기 · 배치만).
        if (!workspaceRoot_.isEmpty()) Manifest["workspaceRoot"] = workspaceRoot_;
        if (!Closing && Manifest == publishedSession_) return;
        hotExitPublishing_ = true; ++recoveryWorkers_;
        using Published = std::pair<QJsonObject, std::vector<RecoverySnapshot>>;
        auto* Watcher = new QFutureWatcher<storage::Result<Published>>(this);
        const auto CloseEpoch = hotExitCloseEpoch_;
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Closing, CloseEpoch] {
            auto Result = Watcher->result(); Watcher->deleteLater(); --recoveryWorkers_; hotExitPublishing_ = false;
            // A close can arrive while a periodic recovery manifest is being written.
            // Resume it as soon as this worker is no longer holding the workspace busy.
            const auto ResumeClose = qScopeGuard([this] { tryFinishClose(); });
            if (Closing && CloseEpoch != hotExitCloseEpoch_) return;
            if (!Result.HasValue()) { if (Closing) cancelHotExitClose(QString::fromStdString(Result.Failure().code_)); else ShowShellError(tr("복구 세션 보존 실패: %1").arg(QString::fromStdString(Result.Failure().code_))); return; }
            publishedSession_ = Result.Value().first;
            for (const auto& Receipt : Result.Value().second) if (auto Tab = find(QString::fromStdString(Receipt.document_.id_))) Tab->checkpointReceipt_ = Receipt;
            // The replacement manifest is durable before retiring the imported session's snapshots. Only the
            // restored documents' copies go; a document that did not restore keeps its copy in the recovery list.
            if (!restoredOriginals_.empty()) {
                restoringSessionId_.clear();
                auto Originals = std::exchange(restoredOriginals_, {}); auto Store = recovery_;
                auto* Cleanup = new QFutureWatcher<storage::Result<storage::Unit>>(this); ++recoveryWorkers_;
                connect(Cleanup, &QFutureWatcherBase::finished, this, [this, Cleanup] {
                    if (!Cleanup->result().HasValue()) ShowShellError(tr("이전 복구 사본을 정리하지 못했습니다."));
                    Cleanup->deleteLater(); --recoveryWorkers_; tryFinishClose();
                });
                Cleanup->setFuture(QtConcurrent::run([Store, Originals, Lease = std::exchange(restoringLock_, {})]()->storage::Result<storage::Unit> {
                    for (const auto& Original : Originals) {
                        auto Removed = Store->RemoveThrough(Original.document_.id_, Original.document_.generation_, Original.document_.revision_);
                        if (!Removed.HasValue()) return Removed.Failure();
                    }
                    return storage::Unit{};
                }));
            }
            if (Closing) {
                // EPUB edits are preserved by their draft, not by a session snapshot.
                for (const auto& Tab : documents_) if (Tab->Dirty() && !hotExitDiscard_.contains(Tab->id_) && !Tab->pane_->IsEpub()) {
                    if (!Tab->checkpointReceipt_ || !Tab->session_->AuthorizeRecoveryClose(*Tab->checkpointReceipt_)) { cancelHotExitClose(tr("보존한 문서 버전이 현재 편집 내용과 다릅니다.")); return; }
                }
                if (hotExitProgress_) { hotExitProgress_->reset(); hotExitProgress_->deleteLater(); hotExitProgress_.clear(); }
                hotExitReady_ = true;
                const auto Tabs = documents_;
                for (const auto& Tab : Tabs) retire(Tab, true, !hotExitDiscard_.contains(Tab->id_));
                hotExitClosing_ = false;
                update();
            }
        });
        auto Store = recovery_; const auto Id = workspaceId_;
        // The previous session ends once this window's manifest is durable, also after a partial restore:
        // keeping it would reopen the restored documents a second time at the next start.
        const auto RetireSession = restoringSessionId_;
        Watcher->setFuture(QtConcurrent::run([Store, Id, RetireSession, Manifest, Captures = std::move(Captures)]() mutable ->storage::Result<Published> {
            std::vector<RecoverySnapshot> Receipts; auto Entries = Manifest["documents"].toArray();
            for (auto& Capture : Captures) {
                const auto Text = Capture.textState_;
                auto Result = Store->Store(std::move(Capture)); if (!Result.HasValue()) return Result.Failure();
                // Nothing completes the record after this window is gone, and the original may change until the next start.
                if (auto Completed = Store->CompleteText(Text); !Completed.HasValue()) return Completed.Failure();
                auto Receipt = std::move(Result.Value());
                for (qsizetype At = 0; At < Entries.size(); ++At) {
                    auto Item = Entries[At].toObject(); if (Item["documentId"].toString().toStdString() != Receipt.document_.id_) continue;
                    Item["snapshot"] = QFileInfo(QString::fromStdString(Receipt.snapshotPath_)).fileName(); Item["sha256"] = QString::fromStdString(Receipt.checksum_);
                    Item["generation"] = QString::number(Receipt.document_.generation_); Item["revision"] = QString::number(Receipt.document_.revision_); Entries[At] = Item;
                }
                Receipts.push_back(std::move(Receipt));
            }
            Manifest["documents"] = Entries; auto Saved = Store->StoreSession(Id, Manifest);
            if (!Saved.HasValue()) return Saved.Failure();
            if (!RetireSession.isEmpty() && !Store->RemoveSession(RetireSession)) return storage::Error{storage::ErrorCategory::Unavailable, "document-hotexit-session-retire"};
            return Published{Manifest, std::move(Receipts)};
        }));
    }
    bool DocumentWorkspaceWidget::RestoreHotExit(const QString& SessionId, const std::optional<QStringList>& Documents)
    {
        // The caller decides: HotExit reopens a cleanly closed window, the restart prompt an abnormally ended one.
        if (hosted_ || !documents_.empty()) return false;
        auto Lock = std::make_shared<QLockFile>(recovery_->SessionLockPath(SessionId)); Lock->setStaleLockTime(0);
        if (recovery_->SessionLockPath(SessionId).isEmpty() || !Lock->tryLock()) return false;
        restoringLock_ = std::move(Lock); restoringSessionId_ = SessionId;
        auto Store = recovery_; ++recoveryWorkers_;
        auto* Watcher = new QFutureWatcher<storage::Result<QJsonObject>>(this);
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Documents] {
            auto Result = Watcher->result(); Watcher->deleteLater(); --recoveryWorkers_;
            if (!Result.HasValue()) { restoringLock_.reset(); restoringSessionId_.clear(); ShowShellError(tr("복구 세션을 읽지 못했습니다: %1").arg(QString::fromStdString(Result.Failure().code_))); return; }
            const auto Manifest = Result.Value();
            if (const auto Root = Manifest["workspaceRoot"].toString(); !Root.isEmpty() && (RemotePath(Root) || QFileInfo(Root).isDir())) OpenWorkspace(Root, WorkspaceOrigin::HotExit);
            restoredActive_ = Manifest["activeDocumentId"].toString(); pendingHotExitRestore_ = true;
            for (const auto& Value : Manifest["documents"].toArray()) {
                const auto Item = Value.toObject(); QJsonObject Reply; const auto Kind = Item["kind"].toString();
                // Unchosen documents with preserved edits stay in the recovery list; unchanged ones reopen.
                const bool Preserved = !Item["snapshot"].toString().isEmpty() || !Item["draft"].toString().isEmpty();
                if (Documents && Preserved && !Documents->contains(Item["documentId"].toString())) continue;
                if (Kind == "comic") {
                    Reply = open(Item["path"].toString(), false, {}, false);
                } else if (Kind == "epub") {
                    // D9: an EPUB with a draft is compared with the file first (nextEpubRestore); others reopen in their mode.
                    if (!Item["draft"].toString().isEmpty()) { epubRestoreQueue_.append(Item); continue; }
                    if (Item["mode"].toString() == "edit") Reply = OpenForEpubEdit(Item["path"].toString(), Item["locator"].toString(), Item["chapter"].toInt(-1));
                    else {
                        Reply = open(Item["path"].toString(), false, {}, false);
                        if (auto Tab = find(Reply["documentId"].toString())) Tab->restorePosition_ = QJsonObject{{"locator", Item["locator"].toString()}};
                    }
                } else if (Kind == "pdf") {
                    // D10: the snapshot reattaches to the original only while the original keeps its SHA-256.
                    if (!Item["snapshot"].toString().isEmpty()) {
                        pendingRecoveryBaseline_ = Item["baselineSha256"].toString();
                        Reply = Handle({{"action", "recover"}, {"path", recoveryRoot_ + "/" + Item["snapshot"].toString()}});
                        pendingRecoveryBaseline_.clear();
                    } else if (!Item["path"].toString().isEmpty()) Reply = open(Item["path"].toString(), false, {}, false);
                    if (auto Tab = find(Reply["documentId"].toString())) Tab->restorePosition_ = Item["position"].toObject();
                } else {
                    if (!Item["snapshot"].toString().isEmpty()) Reply = Handle({{"action", "recover"}, {"path", recoveryRoot_ + "/" + Item["snapshot"].toString()}});
                    else if (!Item["path"].toString().isEmpty()) Reply = open(Item["path"].toString(), false, {}, false);
                    if (Item["snapshot"].toString().isEmpty()) if (auto Tab = find(Reply["documentId"].toString())) {
                        const auto Position = Item["position"].toObject(); TextRecoveryState State;
                        const auto At = [&Position](const char* Key) { return qMax<qint64>(0, Position[QLatin1String(Key)].toInteger()); };
                        State.anchor_ = At("anchor"); State.caret_ = At("caret"); State.firstLine_ = At("firstLine");
                        State.xOffset_ = At("xOffset"); State.firstSubLine_ = At("firstSubLine");
                        Tab->cleanRestoreState_ = State;
                    }
                }
                restoredIds_[Item["documentId"].toString()] = Reply["documentId"].toString();
                if (Reply.contains("error")) { restorationIncomplete_ = true; ShowShellError(tr("일부 문서를 복원하지 못했습니다. 복구 사본은 유지합니다.")); }
            }
            pendingHotExitRestore_ = false;
            if (!epubRestoreQueue_.isEmpty()) QTimer::singleShot(0, this, [this] { nextEpubRestore(); });
            const auto Geometry = QByteArray::fromBase64(Manifest["geometry"].toString().toLatin1());
            if (!Geometry.isEmpty() && isWindow()) hc::ui::RestoreWindowGeometry(*this, Geometry);
        });
        const auto Profile = qApp->property("documentRecoveryProfile").toString();
        Watcher->setFuture(QtConcurrent::run([Store, SessionId, Profile]()->storage::Result<QJsonObject> {
            auto Session = Store->ReadSession(SessionId); if (!Session.HasValue()) return Session.Failure();
            if (Session.Value()["profileId"].toString() != Profile) return viewerRecovery::Failure("document-session-owner");
            auto Latest = Store->List(); if (!Latest.HasValue()) return Latest.Failure();
            auto Json = Session.Value(); auto Items = Json["documents"].toArray();
            for (qsizetype At = 0; At < Items.size(); ++At) {
                auto Item = Items[At].toObject(); if (Item["snapshot"].toString().isEmpty()) continue;
                for (const auto& Record : Latest.Value()) if (Record.document_.id_ == Item["documentId"].toString().toStdString() && Record.ownerWindow_ == SessionId.toStdString()) {
                    Item["snapshot"] = QFileInfo(QString::fromStdString(Record.snapshotPath_)).fileName(); Item["sha256"] = QString::fromStdString(Record.checksum_);
                    Item["generation"] = QString::number(Record.document_.generation_); Item["revision"] = QString::number(Record.document_.revision_); break;
                }
                Items[At] = Item;
            }
            QJsonArray Remaining;
            for (const auto& Value : Items) {
                const auto Item = Value.toObject(); DocumentSnapshot Stamp; Stamp.id_ = Item["documentId"].toString().toStdString();
                Stamp.generation_ = Item["generation"].toString().toULongLong(); Stamp.revision_ = Item["revision"].toString().toULongLong();
                if (Item["snapshot"].toString().isEmpty() || !Store->IsRetired(Stamp)) Remaining.append(Item);
            }
            Json["documents"] = Remaining; return Json;
        }));
        return true;
    }
    bool DocumentWorkspaceWidget::RequestClose()
    {
        // 창을 닫는 모든 길(X · HotExit · 빠른 보기 닫기)이 여기를 지난다: 다음에 열 때 도구 창 자리를 그대로.
        storeDockSettings();
        // 워크스페이스 상태는 문서를 닫기 전에 남긴다(닫기를 취소해도 해가 없다).
        // 비동기 종료 재시도에서 이미 닫힌 탭 목록으로 마지막 세션을 덮어쓰지 않는다.
        if (!workspaceRoot_.isEmpty() && !closingWorkspace_ && !hotExitReady_) saveWorkspace();
        if (hotExitReady_) {
            const auto Tabs = documents_; for (const auto& Tab : Tabs) retire(Tab, true, !hotExitDiscard_.contains(Tab->id_));
            return documents_.empty() && IsIdle();
        }
        if (hotExitClosing_ || (!hosted_ && hotExitEnabled() && !documents_.empty())) return requestHotExitClose();
        if (searchPanel_ && searchPanel_->Busy()) { ShowShellError(tr("파일 바꾸기가 진행 중입니다. 완료하거나 중지한 뒤 닫으십시오.")); return false; }
        closingWorkspace_ = true;
        while (!documents_.empty()) {
            const auto Count = documents_.size(); closeTab(int(Count - 1));
            if (documents_.size() == Count) return false;
        }
        if (!IsIdle()) return false;
        if (!hosted_ && !recovery_->RemoveSession(workspaceId_)) { ShowShellError(tr("종료한 세션을 정리하지 못했습니다.")); return false; }
        return true;
    }
    bool DocumentWorkspaceWidget::RequestViewerClose()
    {
        if (!hosted_ || !RequestClose()) return false;
        finishWindowClose();
        return true;
    }
    void DocumentWorkspaceWidget::tryFinishClose()
    {
        if(pendingActionsScheduled_)return;
        if(!closingWorkspace_&&std::none_of(documents_.begin(),documents_.end(),[](const auto& Tab){return Tab->closeRequested_||Tab->reloadAfterClose_||Tab->navigationAfterSave_.has_value();}))return;
        pendingActionsScheduled_=true;
        QTimer::singleShot(0,this,[this]{
            pendingActionsScheduled_=false;
            if(closingWorkspace_){if(RequestClose())finishWindowClose();return;}
            const auto Pending=documents_;
            for(const auto& Tab:Pending){
                if(Tab->closed_)continue;
                if(Tab->closeRequested_){const auto At=std::find(documents_.begin(),documents_.end(),Tab);if(At!=documents_.end())closeTab(int(std::distance(documents_.begin(),At)));}
                else if(Tab->reloadAfterClose_&&Tab->pane_->ViewState()["closed"].toBool())load(Tab,true);
                else if(Tab->navigationAfterSave_&&!Tab->saving_&&Tab->pendingToken_.isEmpty()&&!Tab->checkpointing_){
                    const auto State=Tab->session_->Snapshot();
                    if(State.saveState_==DocumentSaveState::Failed||State.saveState_==DocumentSaveState::Conflict)Tab->navigationAfterSave_.reset();
                    else if(!Tab->Dirty())navigateImage(Tab,*std::exchange(Tab->navigationAfterSave_,{}));
                }
            }
        });
    }
    void DocumentWorkspaceWidget::toggleEpubFullscreen() {
        if(inHostPreview()){requestHostFullscreen(!hostFullscreen_);return;}
        auto* Root=window();
        if(epubFullscreen_){epubFullscreen_=false;Root->showNormal();if(epubWasMaximized_)Root->showMaximized();else hc::ui::SetWindowGeometryInWorkArea(*Root, epubWindowGeometry_);}
        else {const auto Tab=active();if(!Tab || !Tab->pane_->IsEpub())return;epubWasMaximized_=Root->isMaximized();epubWindowGeometry_=Root->geometry();epubFullscreen_=true;Root->showFullScreen();}
        if(auto* Chrome=findChild<QWidget*>("documentWindowChrome",Qt::FindDirectChildrenOnly))Chrome->setVisible(!epubFullscreen_);
        if(auto Tab=active())Tab->pane_->Focus();
    }
    void DocumentWorkspaceWidget::escapeViewer()
    {
        if (auto Tab = active(); Tab && Tab->pane_->Video() && Tab->pane_->Video()->Fullscreen()) {
            Tab->pane_->Video()->ExitFullscreen();
            return;
        }
        if (!hosted_ || QApplication::activeModalWidget() || QApplication::activePopupWidget()
            || (preferences_ && preferences_->isVisible())) return;
        if (hostFullscreen_) {
            // 찾기 때문에 잠깐 나온 도구 줄부터 닫는다.
            if (!findChild<ImageFullscreen*>("imageFullscreen")->HideRevealed()) requestHostFullscreen(false);
            else if (auto Tab = active()) Tab->pane_->Focus();
            return;
        }
        // The Escape setting must be current, but an unchanged settings file is not read again.
        if (settingsChanged()) { hc::document::startup::Scope Trace("editor.preferences"); refreshPreferences(); }
        if (closeViewerOnEscape_ && RequestClose()) finishWindowClose();
    }
    void DocumentWorkspaceWidget::finishWindowClose()
    {
        if (!hosted_) { close(); return; }
        // Keep the IPC endpoint alive until Commander observes the accepted
        // close. It owns the outer window and must restore keyboard focus.
        viewerCloseRequested_ = true;
        closingWorkspace_ = false;
        emit StateChanged();
    }
}

namespace hc::document {
QJsonArray DocumentWorkspaceWidget::searchSources() const {
    QJsonArray Sources;
    for (const auto& Tab : documents_) {
        if (Tab->loading_ || Tab->closed_ || (Tab->pane_->ViewId() != "text" && !Tab->pane_->IsMarkdown())) continue;
        // This panel searches a copy of each text in memory. The find bar searches large documents in place.
        if (!Tab->pane_->FitsSearchPanel()) continue;
        Sources.append(QJsonObject{{"path", Tab->path_}, {"document", Tab->id_}, {"text", Tab->pane_->SearchText()},
            {"revision", QString::number(Tab->Revision())}, {"encoding", Tab->input_.encoding_}, {"bom", Tab->input_.bom_}, {"readOnly", Tab->pane_->IsReadOnly()},
            // Untitled and recovered documents live in the recovery folder: results show their name, not that path.
            {"displayName", Tab->temporarySource_.isEmpty() ? QString{} : documentName(*Tab)}});
    }
    return Sources;
}
void DocumentWorkspaceWidget::openSearch(bool Replace, const QString& Root) {
    auto Tab = active(); if (!Tab) Tab = find(searchDocument_);
    const bool Usable = Tab && !Tab->loading_ && (Tab->pane_->ViewId() == "text" || Tab->pane_->IsMarkdown() || Tab->pane_->IsEpub());
    // EPUB 은 책 안에서 찾는다. 그 밖에는 고른 폴더 · 워크스페이스 루트 · 문서 폴더 순(워크스페이스는 문서 없이도 찾는다).
    const bool Book = Usable && Root.isEmpty() && Tab->pane_->IsEpub();
    const auto Folder = !Root.isEmpty() ? Root : Book ? QString() : !workspaceRoot_.isEmpty() ? workspaceRoot_ : !Usable ? QString()
        : !RemotePath(Tab->path_) ? QFileInfo(Tab->path_).absolutePath() : Tab->path_.startsWith("hc://") && Tab->remote_ && Tab->remote_->server_.client_ ? remote::Uri(*remote::Parent(*remote::Parse(Tab->path_))) : QString();
    if (!Book && Folder.isEmpty()) return;
    if(Book && Replace && !hosted_ && !Tab->pane_->EpubEditor())Tab->pane_->Execute({{"action","epub.edit.begin"}});
    const bool ChangedBook=Book && searchDocument_!=Tab->id_; if (Usable) searchDocument_ = Tab->id_;
    if (!searchPanel_) {
        // The ‘파일에서 찾기’ tool window exists from the start (its place is part of the saved layout); the panel joins it now.
        auto* Host = searchTool_->widget();
        searchPanel_ = new search::Panel(Host); Host->layout()->addWidget(searchPanel_); shortcutRouter_->AddScope(searchTool_);
        searchPanel_->SetSources([this] { return searchSources(); });
        searchPanel_->SetRemote(RemoteTextSearch(), [this](const QString& Folder) { return displayPath(Folder); });
        searchPanel_->SetBookSources([this] { const auto Target = find(searchDocument_); return Target ? Target->pane_->CaptureBookSearchSources(Target->id_) : std::function<QJsonArray()>{}; });
        connect(searchPanel_, &search::Panel::Navigate, this, &DocumentWorkspaceWidget::navigateSearch);
        connect(searchPanel_, &search::Panel::EditorRequested, this, [this](const QJsonObject& Context) {
            const auto Target=find(searchDocument_); if(!hosted_||!Target||Target->loading_||!editRequest_.isEmpty())return;
            editRequest_={{"token",QUuid::createUuid().toString(QUuid::Id128)},{"documentId",Target->id_},
                {"generation",QString::number(Target->session_->Snapshot().generation_)},{"format","search"},{"search",Context}};update();
        });
        connect(searchPanel_, &search::Panel::ApplyBuffer, this, [this](quint64 Ticket, const QJsonObject& Source, const QString& Expected, const QString& Replacement) {
            auto Target = find(Source["document"].toString()); QString Error;
            if (!Target || Target->loading_ || Target->saving_ || Target->pane_->IsReadOnly()) Error = tr("문서가 닫혔거나 지금 편집할 수 없습니다.");
            else if (Source.contains("bookBatch")) {
                auto* Editor = Target->pane_->EpubEditor();
                if (!Editor || !Editor->IsReady()) Error = tr("책의 편집 모드를 연 뒤 다시 검색하여 바꾸십시오.");
                else Error = Editor->ApplySearchBatch(Source["bookBatch"].toArray());
            }
            else if (Source["undo"].toBool() && Target->pane_->SearchText() == Replacement) { /* already undone */ }
            else if (!Target->pane_->ApplySearchText(Expected, Replacement)) Error = tr("문서가 검색/치환 후 변경되었습니다.");
            searchPanel_->FinishBuffer(Ticket, Error);
        });
        connect(searchPanel_, &search::Panel::PlacementRequested, this, &DocumentWorkspaceWidget::placeSearch);
        connect(searchPanel_, &search::Panel::SummaryChanged, this, [this](const QString& Summary) { searchTool_->setToolTip(Summary); });
        connect(searchPanel_, &search::Panel::CloseRequested, this, [this] { searchTool_->toggleView(false); });
    }
    const auto Location = searchLocation();
    searchPanel_->setProperty("configuredLocation", Location);
    // The configured place applies the first time; afterwards the tool window reopens where the user left it.
    if (searchPlacement_.isEmpty()) placeSearch(Location);
    else { searchTool_->toggleView(true); searchTool_->bringToFront(); }
    searchPanel_->SetReadOnly(hosted_);
    searchPanel_->Open(Replace, Book ? Tab->path_ : Folder, Book, searchSources());
    if (!Root.isEmpty()) searchPanel_->SetRoot(Root);
    if(ChangedBook)searchPanel_->SourcesChanged();
}
void DocumentWorkspaceWidget::placeSearch(const QString& Requested) {
    if (!searchPanel_ || !searchTool_) return;
    using fm::dock::DropArea;
    // ‘위치’: 하단 패널 = 아래 도구 창(문제 · 출력과 같은 묶음), 콘텐츠 탭 = 중앙 문서 탭, 분리 창 = 떠 있는 창.
    // 임베드(최상위 창 없음)에서는 분리 창 대신 하단 패널이다.
    auto Location = Requested == QLatin1String("epubProblems") ? QStringLiteral("bottom") : Requested;
    if (Location == QLatin1String("floating") && docks_->testConfigFlag(fm::dock::DockManager::NoTopLevelWindows)) Location = QStringLiteral("bottom");
    searchPlacement_ = Location;
    if (searchTool_->isAutoHidden()) docks_->setAutoHidden(searchTool_, false);
    if (Location == QLatin1String("tab")) {
        // The panel's tab hides the document; a reader there gives up the keyboard first.
        releaseFocusFrom(active());
        auto Tab = active(); auto* Area = Tab ? Tab->dock_->dockArea() : nullptr;
        if (Area && Area->dockContainer() == docks_->dockContainer()) docks_->moveDockWidget(searchTool_, DropArea::Center, Area);
        else docks_->moveDockWidget(searchTool_, DropArea::Center);
    } else if (Location == QLatin1String("floating")) {
        const auto Size = QSize(1000, 600);
        const auto Center = mapToGlobal(rect().center());
        if (!searchTool_->isFloating()) docks_->addFloatingDockWidget(searchTool_, QRect(Center - QPoint(Size.width() / 2, Size.height() / 2), Size));
    } else {
        fm::dock::DockArea* Bottom = nullptr;
        for (const auto& Kind : {QStringLiteral("problems"), QStringLiteral("output")})
            if (auto* Tool = tools_.value(Kind); Tool && !Tool->isClosed() && !Tool->isAutoHidden() && !Tool->isFloating() && Tool->dockArea() && !Tool->dockArea()->isCentral()) { Bottom = Tool->dockArea(); break; }
        if (Bottom) docks_->moveDockWidget(searchTool_, DropArea::Center, Bottom, 0);
        else {
            docks_->moveDockWidget(searchTool_, DropArea::Bottom);
            if (searchTool_->dockArea()) docks_->setAreaSize(searchTool_->dockArea(), Qt::Vertical, qBound(220, height() * 30 / 100, 420));
        }
    }
    searchTool_->toggleView(true); searchTool_->bringToFront(); searchPanel_->show();
}
void DocumentWorkspaceWidget::OpenSearchContext(const QJsonObject& Context) {
    openSearch(true); if(searchPanel_)searchPanel_->RestoreContext(Context);
}
QString DocumentWorkspaceWidget::searchLocation() const {
    const auto Value = appliedPreferences_["documentViews"].toObject()["textView"].toObject()["findInFiles"].toObject()["openLocation"].toString();
    // Same default as the settings dialog shows: a file written before this key existed opens a content tab.
    return Value.isEmpty() ? hc::defaults::edit::ViewValue("textView/findInFiles/openLocation").toString() : Value;
}
void DocumentWorkspaceWidget::navigateSearch(const QJsonObject& Row) {
    auto Tab = find(Row["document"].toString());
    if (!Tab) { const auto Reply = open(Row["path"].toString(), false, {}, false); Tab = find(Reply["documentId"].toString()); }
    if (!Tab) return; activate(Tab);
    if(!hosted_ && !Row["resource"].toString().isEmpty() && !Tab->pane_->EpubEditor())Tab->pane_->Execute({{"action","epub.edit.begin"}});
    auto* Wait = new QTimer(this); Wait->setInterval(30); auto Attempts = std::make_shared<int>(0);
    connect(Wait, &QTimer::timeout, this, [this, Wait, Id = Tab->id_, Row, Attempts] {
        auto Current = find(Id); if (!Current || ++*Attempts > 1000) { Wait->deleteLater(); return; }
        if (Current->loading_) return;
        if (!Row["resource"].toString().isEmpty()) {
            auto* Editor = Current->pane_->EpubEditor();
            if(Editor && !Editor->IsReady())return;
            if (Editor && Editor->IsReady()) {
                Editor->SelectSearchRange(Row["resource"].toString(), Row["start"].toInteger(), Row["length"].toInteger());
                // 미리보기에서 보기 (result context menu): the same command as the source context menu.
                if (Row["preview"].toBool()) if (auto* Locate = Editor->findChild<QAction*>("epubLocateSource")) Locate->trigger();
            }
            else if(Row["chapter"].toInt(-1)>=0)Current->pane_->Execute({{"action","epub.reader.chapter"},{"value",Row["chapter"]}});
        } else Current->pane_->SelectSearchRange(Row["start"].toInteger(), Row["length"].toInteger()); Wait->deleteLater();
    }); Wait->start();
}
}

// ============================================================================================ 도킹
namespace hc::document {
namespace {
// 배치 상태의 판(fmdock saveState userVersion). 도구 창 구성이 바뀌면 올린다 — 옛 상태는 기본 배치가 된다.
constexpr int DockLayoutVersion = 1;
constexpr fm::dock::DockWidget::Features LayoutLock = fm::dock::DockWidget::Movable | fm::dock::DockWidget::Floatable | fm::dock::DockWidget::Pinnable;
}
void DocumentWorkspaceWidget::hideFullscreenDocks(QList<QPointer<QWidget>>& Hidden)
{
    const auto Tab = active();
    auto* ActiveArea = Tab ? Tab->dock_->dockArea() : nullptr;
    const auto Hide = [&Hidden](QWidget* Widget) {
        if (!Widget || Widget->isHidden()) return;
        if (!Hidden.contains(Widget)) Hidden.append(Widget);
        Widget->hide();
    };
    // Keep the document in its dock and temporarily remove the surrounding layout rows and columns.
    if (ActiveArea) Hide(ActiveArea->findChild<QWidget*>("fmDockAreaTitleBar", Qt::FindDirectChildrenOnly));
    for (auto* Dock : docks_->dockWidgets())
        if (Dock->dockArea() != ActiveArea && !Dock->isFloating()) Hide(Dock->dockArea());
    // 문서만 남으면 화면 가장자리에 묶음의 테두리를 그리지 않는다.
    for (auto* Area : docks_->dockContainer()->dockAreas()) Area->setFrameVisible(Area != ActiveArea);
    if (Tab)
        for (auto* Canvas : Tab->pane_->findChildren<QAbstractScrollArea*>())
            if (Canvas->frameShape() != QFrame::NoFrame && (qobject_cast<ImageReadingView*>(Canvas) || Canvas->objectName() == QLatin1String("canvasScrollArea"))) {
                fullscreenFrames_.append({Canvas, Canvas->frameShape()});
                Canvas->setFrameShape(QFrame::NoFrame);
            }
    for (auto* Bar : docks_->findChildren<QWidget*>(QRegularExpression(QStringLiteral("^fmDockSideBar")), Qt::FindDirectChildrenOnly))
        Hide(Bar);
}
void DocumentWorkspaceWidget::refreshReadingFullscreenDocks()
{
    auto* Area = currentDock_ ? currentDock_->dockArea() : nullptr;
    if (Area && Area->dockContainer() == docks_->dockContainer()) {
        // Collapsing the dock itself can leave a whole splitter branch occupying space.
        for (QWidget* Branch = Area; Branch != docks_->dockContainer(); Branch = Branch->parentWidget()) {
            if (imageFullscreenHidden_.removeAll(Branch)) Branch->show();
            if (auto* Parent = qobject_cast<QSplitter*>(Branch->parentWidget())) {
                for (int Index = 0; Index < Parent->count(); ++Index)
                    if (auto* Sibling = Parent->widget(Index); Sibling != Branch) hideReadingFullscreenWidget(Sibling);
            }
        }
    }
    hideFullscreenDocks(imageFullscreenHidden_);
}
void DocumentWorkspaceWidget::hideReadingFullscreenWidget(QWidget* Widget)
{
    if (Widget->isHidden()) return;
    if (!imageFullscreenHidden_.contains(Widget)) imageFullscreenHidden_.append(Widget);
    Widget->hide();
}
void DocumentWorkspaceWidget::restoreReadingFullscreenDocks()
{
    // Dock open states can change while the workspace's layout is hidden.
    for (const auto& Widget : std::exchange(imageFullscreenHidden_, {})) {
        if (!Widget) continue;
        if (auto* Area = qobject_cast<fm::dock::DockArea*>(Widget.data()); Area && !Area->openDockWidgetsCount()) continue;
        if (Widget->objectName() == QLatin1String("fmDockSplitter")) {
            const auto Areas = Widget->findChildren<fm::dock::DockArea*>();
            if (std::none_of(Areas.cbegin(), Areas.cend(), [](auto* Area) { return Area->openDockWidgetsCount() > 0; })) continue;
        }
        if (Widget->parentWidget() == docks_ && Widget->objectName().startsWith(QLatin1String("fmDockSideBar"))) {
            const auto Tabs = Widget->findChildren<QWidget*>(Qt::FindDirectChildrenOnly);
            if (std::none_of(Tabs.cbegin(), Tabs.cend(), [](QWidget* Tab) { return !Tab->isHidden(); })) continue;
        }
        Widget->show();
    }
    restoreFullscreenFrames();
}
void DocumentWorkspaceWidget::restoreFullscreenFrames()
{
    // 패널 안에서는 둘레가 이미 패널의 테두리다.
    for (auto* Area : docks_->dockContainer()->dockAreas()) Area->setFrameVisible(!inHostPreview());
    for (const auto& [Canvas, Shape] : std::exchange(fullscreenFrames_, {}))
        if (Canvas) Canvas->setFrameShape(Shape);
}
void DocumentWorkspaceWidget::buildDocks()
{
    using namespace fm::dock;
    docks_ = new DockManager(this); docks_->setObjectName("documentDocks");
    // 임베드(HyperViewer 빠른 보기)는 다른 창 안에 있다: 떠 있는 창을 만들지 않는다(07 §7.2).
    if (hosted_) docks_->setConfigFlag(DockManager::NoTopLevelWindows);
    docks_->setShortcutSource(this);
    docks_->setDockMenuHook([this](DockWidget* Dock, const QPoint& Global) { return showDocumentMenu(Dock, Global); });
    connect(docks_, &DockManager::focusedDockWidgetChanged, this, [this](DockWidget*, DockWidget* Now) { if (auto Tab = tabOf(Now)) setCurrentDocument(Tab->dock_); });
    connect(docks_, &DockManager::dockAreaCreated, this, &DocumentWorkspaceWidget::watchArea);
    connect(docks_->dockContainer(), &DockContainer::dockAreasChanged, this, [this] {
        if (readingFullscreenDocks_) refreshReadingFullscreenDocks();
    }, Qt::QueuedConnection);
    docks_->ensureCentralArea();
    toolHosts_.insert(QStringLiteral("outline"), new DocumentToolHost(tr("이 문서에는 개요가 없습니다."), false));
    toolHosts_.insert(QStringLiteral("bookTree"), new DocumentToolHost(tr("EPUB을 편집하면 책 구조가 여기에 나옵니다."), false));
    toolHosts_.insert(QStringLiteral("problems"), new DocumentToolHost(tr("이 문서에는 문제 목록이 없습니다."), false));
    toolHosts_.insert(QStringLiteral("output"), new DocumentToolHost(tr("빌드 로그 · EPUBCheck 출력이 여기에 나옵니다."), true));
    for (auto At = toolHosts_.cbegin(); At != toolHosts_.cend(); ++At) At.value()->setObjectName(QStringLiteral("documentTool.") + At.key());
    tools_.insert(QStringLiteral("outline"), makeTool(QStringLiteral("outline"), tr("개요"), toolHosts_["outline"]));
    tools_.insert(QStringLiteral("bookTree"), makeTool(QStringLiteral("bookTree"), tr("책 구조"), toolHosts_["bookTree"]));
    tools_.insert(QStringLiteral("problems"), makeTool(QStringLiteral("problems"), tr("문제"), toolHosts_["problems"]));
    tools_.insert(QStringLiteral("output"), makeTool(QStringLiteral("output"), tr("출력"), toolHosts_["output"]));
    auto* SearchHost = new QWidget; SearchHost->setObjectName("documentSearchHost");
    auto* SearchLayout = new QVBoxLayout(SearchHost); SearchLayout->setContentsMargins(0, 0, 0, 0); SearchLayout->setSpacing(0);
    searchTool_ = makeTool(QStringLiteral("search"), tr("파일에서 찾기"), SearchHost);
    // Ctrl+Q 빠른 보기에는 탐색기가 없다(설계 5.1).
    if (!property("hc.quickPreview").toBool()) buildExplorer();
    if (hosted_) {
        // 좁은 패널: 도구 창은 사이드바(자동 숨김)에서 시작한다. 탐색기 · 개요 · 파일에서 찾기만 처음부터 탭이 보인다.
        if (explorerTool_) docks_->addAutoHideDockWidget(SideBarLocation::Left, explorerTool_);
        docks_->addAutoHideDockWidget(SideBarLocation::Left, tools_["outline"]);
        docks_->addAutoHideDockWidget(SideBarLocation::Left, tools_["bookTree"]);
        docks_->addAutoHideDockWidget(inHostPreview() ? SideBarLocation::Left : SideBarLocation::Bottom, searchTool_);
        docks_->addAutoHideDockWidget(SideBarLocation::Bottom, tools_["problems"]);
        docks_->addAutoHideDockWidget(SideBarLocation::Bottom, tools_["output"]);
        for (auto* Dock : {tools_["bookTree"], tools_["problems"], tools_["output"]}) Dock->toggleView(false);
        connect(docks_, &DockManager::autoHideChanged, this, [this](DockWidget* Dock, bool Hidden) {
            if (!inHostPreview() || toolSyncing_ || docks_->isRestoringState()) return;
            const auto Kind = Dock->property("hc.toolKind").toString();
            if (Hidden) previewPinned_.remove(Kind); else previewPinned_.insert(Kind);
            const QScopedValueRollback Guard(toolSyncing_, true);
            if (const auto Tab = active()) for (const auto& Item : Tab->toolPanels_)
                if (Item.kind_ == Kind && Item.toggle_ && Item.toggle_->isChecked() == Hidden) Item.toggle_->trigger();
        });
    } else {
        // 시안: 아래 = 파일에서 찾기 | 문제(문서 열 아래), 왼쪽 위 = 탐색기, 왼쪽 아래 = 개요 | 책 구조, 출력 = 아래 자동 숨김.
        // 탐색기는 처음부터 열려 있다. 문서별 도구 창은 해당 문서가 활성화되면 표시 조건을 적용한다.
        auto* Bottom = docks_->addDockWidget(DropArea::Bottom, searchTool_);
        docks_->addDockWidgetTab(tools_["problems"], Bottom);
        auto* Left = docks_->addDockWidget(DropArea::Left, explorerTool_);
        auto* Below = docks_->addDockWidget(DropArea::Bottom, tools_["outline"], Left);
        docks_->addDockWidgetTab(tools_["bookTree"], Below);
        docks_->setAreaSize(Bottom, Qt::Vertical, 200);
        docks_->setAreaSize(Left, Qt::Horizontal, 260);
        docks_->addAutoHideDockWidget(SideBarLocation::Bottom, tools_["output"]);
        for (auto* Dock : {tools_["outline"], tools_["bookTree"], tools_["problems"], tools_["output"], searchTool_}) Dock->toggleView(false);
    }
    dockDefaultLayout_ = docks_->saveState(DockLayoutVersion);
    docks_->setDefaultLayout(dockDefaultLayout_);
    // 다른 프로세스 창(미리보기 · EPUB · 한글)에 간 포커스는 Qt가 모른다: 그 창의 문서를 포커스 문서로 삼는다.
    nativeFocus_ = new QTimer(this); nativeFocus_->setObjectName("documentNativeFocus"); nativeFocus_->setInterval(250);
    connect(nativeFocus_, &QTimer::timeout, this, &DocumentWorkspaceWidget::pollNativeFocus);
    nativeFocus_->start();
}
fm::dock::DockWidget* DocumentWorkspaceWidget::makeTool(const QString& Kind, const QString& Title, QWidget* Content)
{
    using fm::dock::DockWidget;
    auto* Dock = new DockWidget(QStringLiteral("tool:") + Kind, Title, this);
    Dock->setWidget(Content, DockWidget::InsertMode::ForceNoScrollArea);
    Dock->setProperty("hc.toolKind", Kind);
    connect(Dock, &DockWidget::viewToggled, this, [this, Kind](bool Open) {
        if (toolSyncing_ || !docks_ || docks_->isRestoringState()) return;
        if (panelBar_ && Kind == "outline" && !Open) panelOutline_ = false;
        if (!hosted_ && toolHosts_.contains(Kind)) {
            if (!toolAvailable(Kind)) { if (Open) showTool(Kind, false); return; }
            if (Kind == QLatin1String("output")) outputToolOpen_ = Open;
        }
        // 사용자가 도구 창을 열거나 닫았다: 포커스 문서 화면의 켜기 · 끄기(개요 단추 등)를 맞춘다. 포커스 문서는 동작을
        // 실행해 설정까지 남기고, 나머지 문서는 표시만 끈다(다른 문서로 옮겨도 다시 열리지 않게).
        const QScopedValueRollback Guard(toolSyncing_, true);
        const auto Current = active();
        for (const auto& Tab : documents_) for (const auto& Item : Tab->toolPanels_) {
            if (Item.kind_ != Kind || !Item.toggle_ || Item.toggle_->isChecked() == Open) continue;
            if (Tab == Current) Item.toggle_->trigger();
            else if (!Open) { const QSignalBlocker Block(Item.toggle_); Item.toggle_->setChecked(false); }
        }
        if (inHostPreview()) { if (!Open) previewPinned_.remove(Kind); QMetaObject::invokeMethod(this, &DocumentWorkspaceWidget::syncPreviewTools, Qt::QueuedConnection); }
    });
    if (Kind == QLatin1String("search"))
        connect(Dock, &DockWidget::visibilityChanged, this, [this](bool Visible) {
            if (Visible && !searchPanel_) QTimer::singleShot(0, this, [this] { if (!searchPanel_) openSearch(false); });
        });
    return Dock;
}
void DocumentWorkspaceWidget::watchArea(fm::dock::DockArea* Area)
{
    if (!Area || Area->property("hc.watched").toBool()) return;
    Area->setProperty("hc.watched", true);
    if (inHostPreview()) Area->setFrameVisible(false);
    connect(Area, &fm::dock::DockArea::currentChanged, this, [this, Guard = QPointer<fm::dock::DockArea>(Area)] {
        if (!Guard || docks_->isRestoringState()) return;
        // 포커스 문서가 든 묶음에서 탭을 바꿨거나(그 문서가 가려짐) 마지막으로 쓴 문서 묶음이면 그 앞 탭을 따른다.
        const auto Tab = tabOf(Guard->currentDockWidget());
        const bool Holds = currentDock_ && currentDock_->dockArea() == Guard;
        if (Tab && (Holds || Guard == docks_->lastActiveCentralArea() || !currentDock_)) setCurrentDocument(Tab->dock_);
        else if (Holds && !currentDock_->isCurrentTab()) pickCurrentDocument();
    });
}
void DocumentWorkspaceWidget::setCurrentDocument(fm::dock::DockWidget* Dock)
{
    const auto Tab = tabOf(Dock);
    if (!Tab || Tab->dock_ == currentDock_) return;
    currentDock_ = Tab->dock_;
    if (readingFullscreenDocks_) refreshReadingFullscreenDocks();
    bool Refocus = std::exchange(focusReleased_, false);
    // Fallback for switches that did not release first: a hidden foreign view that kept the Win32
    // focus still receives every key, including the ones that would switch back.
    const auto Native = reinterpret_cast<HWND>(window()->winId()); const auto Root = GetAncestor(Native, GA_ROOT);
    if (const auto Focus = GetFocus(); Root && Focus && !IsWindowVisible(Focus) && GetWindowThreadProcessId(Focus, nullptr) != GetCurrentThreadId()
        && GetAncestor(GetForegroundWindow(), GA_ROOT) == Root && !QApplication::activeModalWidget() && !QApplication::activePopupWidget()) {
        QApplication::setActiveWindow(window());
        if (GetWindowThreadProcessId(Root, nullptr) == GetCurrentThreadId()) SetActiveWindow(Root);
        SetFocus(Native); Refocus = true;
    }
    setFocusProxy(Tab->pane_->InputWidget());
    if (Refocus || (!Tab->loading_ && (Tab->pane_->ViewId() == "pdf" || Tab->pane_->IsProcessDocument()) && !Tab->pane_->Owns(QApplication::focusWidget())))
        Tab->pane_->Focus();
    syncToolHosts();
    update();
}
void DocumentWorkspaceWidget::pickCurrentDocument()
{
    // 포커스 문서가 닫혔거나 가려졌다: 마지막 문서 묶음의 앞 탭, 없으면 보이는 아무 문서.
    std::shared_ptr<Tab> Next;
    if (auto* Area = docks_->lastActiveCentralArea()) Next = tabOf(Area->currentDockWidget());
    if (!Next) for (const auto& Each : documents_) if (!Each->closed_ && !Each->dock_->isClosed() && Each->dock_->isCurrentTab()) { Next = Each; break; }
    if (!Next) for (const auto& Each : documents_) if (!Each->closed_) { Next = Each; break; }
    if (Next) { setCurrentDocument(Next->dock_); return; }
    currentDock_.clear(); setFocusProxy(nullptr); syncToolHosts(); update();
}
void DocumentWorkspaceWidget::collectToolPanels()
{
    for (const auto& Tab : documents_) {
        if (Tab->closed_ || Tab->loading_ || !Tab->pane_) continue;
        const auto Items = Tab->pane_->TakeToolPanels();
        if (Items.isEmpty()) continue;
        const auto Name = documentName(*Tab);
        for (const auto& Item : Items) {
            auto* Host = toolHosts_.value(Item.kind_); if (!Host || !Item.widget_) continue;
            Host->Add(Tab->id_, Name, Item.widget_, Item.label_);
            if (panelBar_ && Item.toggle_) {
                const QSignalBlocker Block(Item.toggle_);
                Item.toggle_->setChecked(false);
                if (Item.kind_ == "outline") connect(Item.toggle_.data(), &QAction::triggered, this, [this](bool On) {
                    if (toolSyncing_) return;
                    panelOutline_ = On;
                    syncPreviewTools();
                });
            }
            // 화면의 켜기 · 끄기(개요 단추 · 진단 패널 · 책 구조 패널)는 이 문서가 포커스일 때 도구 창을 연다 · 닫는다.
            if (Item.toggle_) connect(Item.toggle_.data(), &QAction::toggled, this, [this, Kind = Item.kind_, Id = Tab->id_](bool On) {
                if (toolSyncing_) return;
                const auto Owner = find(Id); if (!Owner || active() != Owner) return;
                if (inHostPreview()) {
                    if (!On) previewPinned_.remove(Kind);
                    syncPreviewTools();
                    // 좁으면 띠에서 펼쳐 보인다.
                    if (auto* Dock = tools_.value(Kind); Dock && Dock->isAutoHidden() && !hostFullscreen_) docks_->expandAutoHide(On ? Dock : nullptr);
                    return;
                }
                showTool(Kind, On, On);
            });
            Tab->toolPanels_.append(Item);
        }
        if (Tab == active()) syncToolHosts();
    }
}
void DocumentWorkspaceWidget::syncToolHosts()
{
    const auto Tab = active();
    for (auto* Host : std::as_const(toolHosts_)) Host->SetActiveOwner(Tab ? Tab->id_ : QString());
    if (!hosted_ || !Tab) return;
    if (inHostPreview()) { syncPreviewTools(); return; }
    for (const auto& Item : Tab->toolPanels_) if (Item.toggle_ && Item.toggle_->isChecked()) showTool(Item.kind_, true);
}
bool DocumentWorkspaceWidget::toolAvailable(const QString& Kind) const
{
    auto* Host = toolHosts_.value(Kind);
    if (hosted_ || !Host) return true;
    const auto Tab = active();
    // EPUB 읽기로 전환해도 편집 초안과 편집 패널은 메모리에 남는다.
    return Tab && !Tab->loading_ && Host->HasOwner(Tab->id_) && Tab->pane_->Kind() != DocumentViewKind::EpubRead;
}
bool DocumentWorkspaceWidget::previewToolsWide() const { return width() >= 1100; }
void DocumentWorkspaceWidget::syncPreviewTools()
{
    using namespace fm::dock;
    const auto Tab = active();
    // 다음 문서를 읽는 동안에는 앞 문서의 배치를 둔다. 전체 화면은 도구 창을 모두 감추고, 나올 때 다시 부른다.
    if (!inHostPreview() || (!panelBar_ && property("hc.compactPreview").toBool()) || hostFullscreen_ || readingFullscreenDocks_ || toolSyncing_
        || docks_->isRestoringState() || !Tab || Tab->loading_) return;
    const QScopedValueRollback Guard(toolSyncing_, true);
    previewWide_ = previewToolsWide();
    const bool Source = Tab->pane_->ViewId() == "text";
    const auto Checked = [&](const QString& Kind) {
        return std::any_of(Tab->toolPanels_.cbegin(), Tab->toolPanels_.cend(), [&](const auto& Item) { return Item.kind_ == Kind && Item.toggle_ && Item.toggle_->isChecked(); });
    };
    const auto Place = [this](const QString& Kind, SideBarLocation Side, bool Shown, bool Docked, int Extent) {
        auto* Dock = tools_.value(Kind);
        if (!Dock || Dock->isFloating()) return;
        if (!Shown) { if (!Dock->isClosed()) Dock->toggleView(false); return; }
        const bool Left = Side == SideBarLocation::Left;
        if (Docked && Dock->isAutoHidden()) {
            Dock->toggleView(true);
            docks_->moveDockWidget(Dock, Left ? DropArea::Left : DropArea::Bottom);
            if (auto* Area = Dock->dockArea()) docks_->setAreaSize(Area, Left ? Qt::Horizontal : Qt::Vertical, Extent);
        } else if (!Docked && !Dock->isAutoHidden()) {
            docks_->setAutoHidden(Dock, true, Side);
            // 띠의 순서는 개요, 파일에서 찾기다. 띠는 새 탭을 끝에 붙인다.
            if (Left && searchTool_->isAutoHidden() && searchTool_->autoHideSide() == Side) {
                docks_->setAutoHidden(searchTool_, true, SideBarLocation::Right); docks_->setAutoHidden(searchTool_, true, Side);
            }
        }
        if (Dock->isClosed()) Dock->toggleView(true);
    };
    const auto Pinned = [this](const char* Kind) { return previewWide_ || previewPinned_.contains(QLatin1String(Kind)); };
    const bool Outline = Checked("outline"), Problems = Checked("problems");
    if (panelBar_) {
        // 패널 탭은 뷰어의 개요 기본값을 읽거나 덮어쓰지 않는다. 테마 변경 때도 이 탭에서 고른 상태를 쓴다.
        for (const auto& Item : Tab->toolPanels_) {
            if (Item.kind_ != "outline" || !Item.toggle_) continue;
            const QSignalBlocker Block(Item.toggle_);
            Item.toggle_->setChecked(panelOutline_);
        }
        Place("outline", SideBarLocation::Left, panelOutline_, panelOutline_, 260);
        return;
    }
    Place("outline", SideBarLocation::Left, Source, Outline && Pinned("outline"), 260);
    Place("problems", SideBarLocation::Bottom, Problems, Pinned("problems"), qBound(120, height() / 5, 220));
    // 사용자가 탭이나 아래로 옮긴 찾기 창은 그대로 둔다.
    if (searchTool_->isAutoHidden()) {
        if (searchTool_->autoHideSide() != SideBarLocation::Left) docks_->setAutoHidden(searchTool_, true, SideBarLocation::Left);
        const int Strip = !Source ? 0 : tools_.value("outline") && !tools_["outline"]->isAutoHidden() ? 2 : 1;
        if (std::exchange(previewStrip_, Strip) != Strip && searchTool_->isClosed() == (Strip == 1)) searchTool_->toggleView(Strip == 1);
    }
}
void DocumentWorkspaceWidget::syncToolViews()
{
    // 동영상의 챕터 목록은 아래에서 따로 놓는다.
    if (inHostPreview() && !(active() && active()->pane_->IsVideo())) { syncPreviewTools(); return; }
    if (toolSyncing_ || docks_->isRestoringState()) return;
    const auto Tab = active();
    if (hosted_) {
        auto* Outline = tools_.value("outline");
        if (!Outline || property("hc.compactPreview").toBool()) return;
        const auto* Video = Tab && !Tab->loading_ ? Tab->pane_->Video() : nullptr;
        const bool Chapters = Video && Video->OutlineToggle() && Video->OutlineToggle()->isChecked();
        const QScopedValueRollback Guard(toolSyncing_, true);
        if (Chapters && Outline->isAutoHidden() && !Outline->isClosed()) {
            if (docks_->setAutoHidden(Outline, false)) {
                Outline->setProperty("hc.videoOutline", true);
                if (auto* Area = Outline->dockArea()) {
                    // 도크가 이미 선을 그린다. Qt의 0px 분할 핸들은 양쪽으로 잡는 범위를 유지한다.
                    if (auto* Split = qobject_cast<QSplitter*>(Area->parentWidget()); Split && Split->count() == 2) {
                        Split->setProperty("hc.videoPreviousHandle", Split->handleWidth());
                        Split->setHandleWidth(0);
                    }
                    docks_->setAreaSize(Area, Qt::Horizontal, 256);
                }
            }
        } else if (!Chapters && Outline->property("hc.videoOutline").toBool()) {
            Outline->setProperty("hc.videoOutline", false);
            if (auto* Area = Outline->dockArea()) {
                if (auto* Split = qobject_cast<QSplitter*>(Area->parentWidget()); Split && Split->property("hc.videoPreviousHandle").isValid()) {
                    Split->setHandleWidth(Split->property("hc.videoPreviousHandle").toInt());
                    Split->setProperty("hc.videoPreviousHandle", {});
                }
            }
            if (!Outline->isClosed() && !Outline->isFloating() && !Outline->isAutoHidden())
                docks_->setAutoHidden(Outline, true, fm::dock::SideBarLocation::Left);
        }
        return;
    }
    for (auto At = toolHosts_.cbegin(); At != toolHosts_.cend(); ++At) {
        const auto& Kind = At.key();
        const bool Available = toolAvailable(Kind);
        tools_.value(Kind)->toggleViewAction()->setVisible(Available);
        bool Open = false;
        if (Available) {
            if (Kind == QLatin1String("output")) Open = outputToolOpen_;
            else for (const auto& Item : Tab->toolPanels_) {
                if (Item.kind_ == Kind && Item.widget_ && Item.toggle_ && Item.toggle_->isChecked()) { Open = true; break; }
            }
        }
        showTool(Kind, Open);
    }
}
void DocumentWorkspaceWidget::showTool(const QString& Kind, bool Show, bool Front)
{
    auto* Dock = Kind == QLatin1String("search") ? searchTool_ : tools_.value(Kind);
    if (!Dock || (Show && (property("hc.compactPreview").toBool() || !toolAvailable(Kind)))) return;
    const QScopedValueRollback Guard(toolSyncing_, true);
    if (!Show) { if (!Dock->isClosed()) Dock->toggleView(false); return; }
    if (Dock->isClosed()) Dock->toggleView(true);
    // 앞으로: 탭이면 그 탭을, 자동 숨김이면 펼친다.
    if (Front) Dock->bringToFront();
}
void DocumentWorkspaceWidget::fillToolMenu(QMenu* Menu)
{
    Menu->clear();
    const auto Tab = active();
    const auto KeyOf = [this, Tab](const QString& Kind) -> QString {
        if (Kind == QLatin1String("search")) { auto* Find = findChild<QAction*>("document.findInFiles", Qt::FindDirectChildrenOnly); return Find ? Find->shortcut().toString(QKeySequence::NativeText) : QString(); }
        if (Tab) for (const auto& Item : Tab->toolPanels_) if (Item.kind_ == Kind && Item.toggle_) return Item.toggle_->shortcut().toString(QKeySequence::NativeText);
        return {};
    };
    const std::array<std::pair<QString, QString>, 6> Items{{{QStringLiteral("explorer"), tr("탐색기")}, {QStringLiteral("outline"), tr("개요")}, {QStringLiteral("bookTree"), tr("책 구조")},
        {QStringLiteral("problems"), tr("문제")}, {QStringLiteral("output"), tr("출력")}, {QStringLiteral("search"), tr("파일에서 찾기")}}};
    for (const auto& [Kind, Label] : Items) {
        auto* Dock = Kind == QLatin1String("search") ? searchTool_ : tools_.value(Kind);
        // 빠른 보기에는 탐색기가 없다.
        if (!Dock || !toolAvailable(Kind)) continue;
        auto Key = KeyOf(Kind);
        if (Kind == QLatin1String("explorer")) if (auto* Go = findChild<QAction*>("view.explorer", Qt::FindDirectChildrenOnly)) Key = Go->shortcut().toString(QKeySequence::NativeText);
        auto* Item = Menu->addAction(Key.isEmpty() ? Label : Label + QLatin1Char('\t') + Key);
        Item->setObjectName(QStringLiteral("view.tool.") + Kind);
        Item->setCheckable(true); Item->setChecked(Dock && !Dock->isClosed());
        connect(Item, &QAction::triggered, this, [this, Kind](bool On) {
            if (Kind == QLatin1String("search") && On) { openSearch(false); if (!searchPanel_) { searchTool_->toggleView(true); searchTool_->bringToFront(); } return; }
            auto* Dock = Kind == QLatin1String("search") ? searchTool_ : tools_.value(Kind);
            if (!Dock) return;
            if (On) { Dock->toggleView(true); Dock->bringToFront(); } else Dock->toggleView(false);
        });
    }
}
void DocumentWorkspaceWidget::fillLayoutMenu(QMenu* Menu)
{
    Menu->clear();
    auto* Group = new QActionGroup(Menu); Group->setExclusive(true);
    const auto Add = [this, Menu, Group](const QString& Name, const QString& Label) {
        auto* Item = Menu->addAction(Label); Item->setCheckable(true); Item->setChecked(layoutName_ == Name); Group->addAction(Item);
        connect(Item, &QAction::triggered, this, [this, Name] { applyLayout(Name); });
    };
    Add(QString(), tr("기본"));
    Add(QStringLiteral(":focus"), tr("집필"));
    const auto Names = docks_->perspectiveNames();
    if (!Names.isEmpty()) { Menu->addSeparator(); for (const auto& Name : Names) Add(Name, Name); }
    Menu->addSeparator();
    // 명령 · 하위 메뉴 머리의 그림 이름 — 메뉴가 열릴 때 AttachMenuIcons 가 단다(이 채우기 뒤에 이어진다)
    Menu->addAction(tr("현재 배치 저장…"), this, [this] {
        bool Accepted = false;
        const auto Name = hc::ui::InputDialog::getText(this, tr("배치 저장"), tr("배치 이름"), QLineEdit::Normal,
            layoutName_.startsWith(QLatin1Char(':')) ? QString() : layoutName_, &Accepted).trimmed();
        if (!Accepted || Name.isEmpty() || Name.startsWith(QLatin1Char(':'))) return;
        docks_->addPerspective(Name); layoutName_ = Name; storeDockSettings();
    })->setProperty("documentIconName", "layout-save");
    auto* Remove = Menu->addMenu(tr("저장한 배치 삭제")); Remove->menuAction()->setProperty("documentIconName", "layout-delete");
    for (const auto& Name : Names) Remove->addAction(Name, this, [this, Name] {
        docks_->removePerspective(Name); if (layoutName_ == Name) layoutName_.clear(); storeDockSettings();
    });
    Remove->setEnabled(!Names.isEmpty());
    Menu->addSeparator();
    Menu->addAction(tr("기본 배치로 되돌리기"), this, [this] { applyLayout({}); })->setProperty("documentIconName", "reset");
    auto* Lock = Menu->addAction(tr("배치 잠금")); Lock->setObjectName("view.layoutLock");
    Lock->setCheckable(true); Lock->setChecked(docks_->lockedFeatures() != fm::dock::DockWidget::NoFeatures);
    Lock->setToolTip(tr("끌어 놓기 · 떼어 내기 · 자동 숨김을 막습니다. 닫기와 탭 바꾸기는 그대로입니다."));
    connect(Lock, &QAction::toggled, this, [this](bool On) { docks_->lockFeatures(On ? LayoutLock : fm::dock::DockWidget::NoFeatures); storeDockSettings(); });
}
void DocumentWorkspaceWidget::applyLayout(const QString& Name)
{
    if (Name.isEmpty()) { outputToolOpen_ = true; docks_->resetToDefaultLayout(); }
    else if (Name == QLatin1String(":focus")) {
        // 집필: 열린 도구 창을 모두 가장자리 자동 숨김으로 접어 문서를 넓게 쓴다. 다시 기본을 고르면 돌아온다.
        for (auto* Dock : docks_->dockWidgets())
            if (Dock->property("hc.toolKind").isValid() && !Dock->isClosed() && !Dock->isAutoHidden() && !Dock->isFloating()) docks_->setAutoHidden(Dock, true);
    } else if (!docks_->openPerspective(Name)) return;
    layoutName_ = Name;
    // 다시 짠 배치에서 포커스 문서의 도구 창 내용을 맞춘다.
    pickCurrentDocument(); syncToolHosts(); syncToolViews();
    storeDockSettings();
}
void DocumentWorkspaceWidget::storeDockSettings()
{
    // 빠른 보기의 배치는 문서와 너비가 정한다. 뷰어 창이 남긴 배치를 덮어쓰지 않는다.
    if (!docks_ || !chrome_ || inHostPreview()) return;
    auto Settings = chrome_->Settings();
    Settings["dockLayout"] = QString::fromLatin1(docks_->saveState(DockLayoutVersion).toBase64());
    QJsonObject Perspectives;
    const auto Saved = docks_->perspectives();
    for (auto At = Saved.cbegin(); At != Saved.cend(); ++At) Perspectives[At.key()] = QString::fromLatin1(At.value().toBase64());
    Settings["dockPerspectives"] = Perspectives;
    Settings["dockLayoutName"] = layoutName_;
    Settings["dockLocked"] = docks_->lockedFeatures() != fm::dock::DockWidget::NoFeatures;
    Settings["dockSearchPlaced"] = !searchPlacement_.isEmpty();
    // 현재 모드에서 가려져도 사용자가 선택한 출력 탭 표시 상태는 저장한다.
    if (!hosted_) Settings["dockOutputOpen"] = outputToolOpen_;
    if (auto* Button = findChild<QToolButton*>("documentLayoutButton"))
        Button->setText(tr("창 배치: %1").arg(layoutName_.isEmpty() ? tr("기본") : layoutName_ == QLatin1String(":focus") ? tr("집필") : layoutName_));
    // 바뀐 것이 없으면 설정 파일을 다시 쓰지 않는다(닫는 동안 여러 번 불린다).
    if (Settings == chrome_->Settings()) return;
    if (chrome_->ApplySettings(Settings)) emit ChromeSettingsChanged(chrome_->Settings());
}
void DocumentWorkspaceWidget::restoreDockSettings(const QJsonObject& Settings)
{
    // 시작할 때 한 번만(문서를 열기 전에). 설정 파일이 바뀌어 다시 읽혀도 쓰는 중인 배치는 그대로 둔다.
    if (dockRestored_ || !docks_ || inHostPreview()) return;
    dockRestored_ = true;
    QMap<QString, QByteArray> Perspectives;
    const auto Saved = Settings["dockPerspectives"].toObject();
    for (auto At = Saved.begin(); At != Saved.end(); ++At) if (!At.key().startsWith(QLatin1Char(':'))) Perspectives[At.key()] = QByteArray::fromBase64(At.value().toString().toLatin1());
    docks_->setPerspectives(Perspectives);
    const auto State = QByteArray::fromBase64(Settings["dockLayout"].toString().toLatin1());
    if (!State.isEmpty() && documents_.empty() && docks_->restoreState(State, DockLayoutVersion)) {
        layoutName_ = Settings["dockLayoutName"].toString();
        if (Settings["dockSearchPlaced"].toBool()) searchPlacement_ = QStringLiteral("saved");
        if (!hosted_) outputToolOpen_ = !tools_.value(QStringLiteral("output"))->isClosed();
    }
    if (!hosted_) outputToolOpen_ = Settings["dockOutputOpen"].toBool(outputToolOpen_);
    syncToolViews();
    // 잠금은 상태 복원 뒤에(복원이 상태에 든 잠금으로 되돌린다).
    docks_->lockFeatures(Settings["dockLocked"].toBool() ? LayoutLock : fm::dock::DockWidget::NoFeatures);
    if (auto* Button = findChild<QToolButton*>("documentLayoutButton"))
        Button->setText(tr("창 배치: %1").arg(layoutName_.isEmpty() ? tr("기본") : layoutName_ == QLatin1String(":focus") ? tr("집필") : layoutName_));
}
void DocumentWorkspaceWidget::openPreviewBeside(const QString& Id)
{
    using namespace fm::dock;
    const auto Tab = find(Id);
    if (!Tab || Tab->loading_) return;
    if (Tab->previewDock_) { Tab->previewDock_->bringToFront(); return; }
    if (!tabbed_ || !Tab->pane_->CanTakePreview()) return;
    auto* Dock = new DockWidget(QStringLiteral("preview:") + Tab->id_, tr("%1 미리보기").arg(documentName(*Tab)), this);
    Dock->setDocument(true); Dock->setNativeContent(true);
    Dock->setFeatures(DockWidget::Closable | DockWidget::Movable | DockWidget::Floatable | DockWidget::Focusable | DockWidget::CustomCloseHandling);
    Dock->setProperty("hc.previewOf", Tab->id_);
    // 미리보기 칸은 다른 프로세스 창을 품는다: 문서 화면의 분할에서 이 도크로 바로 옮긴다(최상위 창을 거치지 않음).
    auto* Panel = Tab->pane_->TakePreview();
    if (!Panel) { delete Dock; return; }
    Dock->setWidget(Panel, DockWidget::InsertMode::ForceNoScrollArea); Panel->show();
    Tab->previewDock_ = Dock;
    connect(Dock, &DockWidget::closeRequested, this, [this, Id] { closePreviewBeside(Id); });
    if (auto* Area = Tab->dock_->dockArea(); Area && !Tab->dock_->isAutoHidden()) docks_->addDockWidget(DropArea::Right, Dock, Area);
    else docks_->addDockWidgetToCentral(Dock);
    update();
}
void DocumentWorkspaceWidget::closePreviewBeside(const QString& Id)
{
    const auto Tab = find(Id);
    if (!Tab || !Tab->previewDock_) return;
    auto* Dock = Tab->previewDock_.data(); Tab->previewDock_.clear();
    // 미리보기 칸을 문서 화면의 분할로 돌려준 뒤(부모 → 부모) 빈 도크를 지운다.
    Tab->pane_->ReturnPreview();
    Dock->toggleView(false); Dock->deleteLater();
    update();
}
void DocumentWorkspaceWidget::pollNativeFocus()
{
    if (!docks_ || documents_.empty() || !QApplication::activeWindow() || QApplication::activePopupWidget()) return;
    const HWND Focus = GetFocus();
    if (!Focus || QWidget::find(reinterpret_cast<WId>(Focus))) return;
    // 다른 프로세스 창 → 그 창을 품은 우리 위젯 → 그 위젯이 든 문서 도크.
    for (HWND Window = GetParent(Focus); Window; Window = GetParent(Window)) {
        auto* Widget = QWidget::find(reinterpret_cast<WId>(Window));
        if (!Widget) continue;
        for (auto* At = Widget; At; At = At->parentWidget())
            if (auto* Dock = qobject_cast<fm::dock::DockWidget*>(At)) {
                if (const auto Tab = tabOf(Dock); Tab && Tab->dock_ != currentDock_) docks_->setFocusedDockWidget(Dock);
                return;
            }
        return;
    }
}
}
// ============================================================================================ 탐색기 · 워크스페이스
// 설계: documentation/source/261113_hypereditor_explorer_workspace_design.rst 5–6장.
namespace hc::document {
namespace {
std::function<bool(const QString&, const QStringList&)>& WindowRequestHandler()
{
    static std::function<bool(const QString&, const QStringList&)> Handler;
    return Handler;
}
QString FolderName(const QString& Root)
{
    const auto Name = QFileInfo(Root).fileName();
    return Name.isEmpty() ? QDir::toNativeSeparators(Root) : Name;
}
void RememberSetting(const QString& Key, const QVariant& Value)
{
    AppSettings Settings; Settings.setValue(Key, Value); Settings.sync();
}
// 기억한 상위 찾기 선택(workspace/ancestorChoices): "기준 루트|고른 루트" 또는 "기준 루트|none" 줄의 목록.
// '|' 는 Windows 경로에 올 수 없다. 설정 파일에서 사람이 읽고 지울 수 있게 문자열 배열로 둔다.
QMap<QString, QString> AncestorChoices(const QJsonObject& Applied)
{
    QMap<QString, QString> Result;
    for (const auto& Line : PreferenceValue(Applied, QStringLiteral("workspace/ancestorChoices")).toStringList())
        if (const auto At = Line.indexOf(QLatin1Char('|')); At > 0) Result.insert(Line.left(At), Line.mid(At + 1));
    return Result;
}
void StoreAncestorChoices(const QMap<QString, QString>& Choices)
{
    QStringList Lines;
    for (auto At = Choices.cbegin(); At != Choices.cend(); ++At) Lines.append(At.key() + QLatin1Char('|') + At.value());
    RememberSetting(QStringLiteral("workspace/ancestorChoices"), Lines);
}
}
void DocumentWorkspaceWidget::SetWindowRequestHandler(std::function<bool(const QString& Root, const QStringList& Files)> Handler)
{
    WindowRequestHandler() = std::move(Handler);
}
bool DocumentWorkspaceWidget::event(QEvent* Event)
{
    if (Event->type() == QEvent::DynamicPropertyChange && hosted_
        && static_cast<QDynamicPropertyChangeEvent*>(Event)->propertyName() == "hc.compactPreview"
        && property("hc.compactPreview").toBool()) {
        // 세션 표시 옵션이다. 저장된 메뉴·도구 모음 설정과 도크 배치는 바꾸지 않는다.
        chrome_->SetSuppressed(true);
        statusSlot_->parentWidget()->hide();
        for (auto* Tool : std::as_const(tools_)) Tool->toggleView(false);
        searchTool_->toggleView(false);
        if (!panelBar_ && inHostPreview() && qApp->property("hc.documentTab").toBool()) {
            panelBar_ = new DocumentPanelBar(this, [this](const QString& Id) { panelCommand(Id); });
            qApp->installNativeEventFilter(this);
            auto* Rows = static_cast<QVBoxLayout*>(layout());
            Rows->insertWidget(Rows->indexOf(docks_), panelBar_);
            panelBar_->hide();
        }
    }
    // Ctrl+Q 빠른 보기에는 탐색기가 없다(설계 5.1): 창을 만든 뒤 hc.quickPreview 를 붙이면 여기서 뺀다.
    if (Event->type() == QEvent::DynamicPropertyChange && explorerTool_
        && static_cast<QDynamicPropertyChangeEvent*>(Event)->propertyName() == "hc.quickPreview" && property("hc.quickPreview").toBool()) {
        tools_.remove(QStringLiteral("explorer"));
        auto* Tool = std::exchange(explorerTool_, nullptr); explorer_ = nullptr; explorerSignature_.clear();
        docks_->removeDockWidget(Tool); Tool->deleteLater();
        dockDefaultLayout_ = docks_->saveState(DockLayoutVersion); docks_->setDefaultLayout(dockDefaultLayout_);
    }
    // 다른 창에서 PC 를 등록하거나 지웠을 수 있다.
    if (Event->type() == QEvent::WindowActivate) refreshComputers();
    return QWidget::event(Event);
}
void DocumentWorkspaceWidget::buildExplorer()
{
    explorer_ = new ExplorerPanel(hosted_);
    explorer_->setObjectName("documentExplorer");
    explorerTool_ = makeTool(QStringLiteral("explorer"), tr("탐색기"), explorer_);
    tools_.insert(QStringLiteral("explorer"), explorerTool_);
    workspaceSave_ = new QTimer(this); workspaceSave_->setObjectName("documentWorkspaceSave"); workspaceSave_->setSingleShot(true); workspaceSave_->setInterval(1500);
    connect(workspaceSave_, &QTimer::timeout, this, &DocumentWorkspaceWidget::saveWorkspace);
    refreshComputers();
}
void DocumentWorkspaceWidget::refreshComputers()
{
    // 등록 목록만 읽는다. 접속은 탐색기에서 펼칠 때 한다.
    if (!explorer_) return;
    const auto Directory = DocumentConfigDirectory();
    QList<ExplorerPanel::Place> Items;
    for (const auto& Pc : remote::peer::Computers(Directory)) {
        if (!Pc.visible_) continue;
        ExplorerPanel::Place Item;
        Item.root_ = QStringLiteral("hc://%1/").arg(Pc.id_); Item.name_ = Pc.name_;
        Item.source_ = PeerSource(Pc.id_);
        Items.append(std::move(Item));
    }
    explorer_->SetComputers(Items);
}
QString DocumentWorkspaceWidget::displayPath(const QString& Path) const
{
    return explorer_ ? explorer_->DisplayPath(Path) : QDir::toNativeSeparators(Path);
}
QString DocumentWorkspaceWidget::folderName(const QString& Root) const
{
    if (!RemotePath(Root)) return FolderName(Root);
    const auto Text = displayPath(Root);
    return Text.mid(Text.lastIndexOf(QLatin1Char(Root.startsWith("hc://") ? '\\' : '/')) + 1);
}
void DocumentWorkspaceWidget::openInEditor(const QString& Path, bool Folder)
{
    if (!hosted_) { if (Folder) OpenWorkspace(Path); else openByUser(Path); return; }
    if (!editRequest_.isEmpty()) return;
    editRequest_ = {{"token", QUuid::createUuid().toString(QUuid::Id128)}, {"format", "explorer"}, {"path", RemotePath(Path) ? Path : QFileInfo(Path).absoluteFilePath()}, {"folder", Folder}};
    update();
}
void DocumentWorkspaceWidget::connectExplorer()
{
    const auto Add = [this](const QString& Label, const QString& Id, auto Callback) {
        auto* Action = new QAction(Label, this); Action->setObjectName(Id); addAction(Action);
        connect(Action, &QAction::triggered, this, Callback); return Action;
    };
    Add(hosted_ ? tr("HyperEditor에서 폴더 열기…") : tr("폴더 열기…"), QStringLiteral("workspace.openFolder"), [this] { showOpenFolderDialog(); })->setProperty("documentIconName", "open");
    Add(tr("워크스페이스 닫기"), QStringLiteral("workspace.close"), [this] { CloseWorkspace(); })->setEnabled(false);
    Add(tr("탐색기로 이동"), QStringLiteral("view.explorer"), [this] {
        if (!explorerTool_ || !explorer_) return;
        explorerTool_->toggleView(true); explorerTool_->bringToFront();
        explorer_->RevealActive(true);
    })->setProperty("documentIconName", "toc-toggle");
    for (const auto& Command : DocumentShortcutRegistry::Commands()) {
        if (Command.scope_ != QLatin1String("explorer")) continue;
        Add(Command.label_, Command.id_, [this, Id = Command.id_] {
            if (!explorer_) return;
            if (Id == QLatin1String("explorer.open")) explorer_->OpenCurrent(false);
            else if (Id == QLatin1String("explorer.openBeside")) explorer_->OpenCurrent(true);
            else if (Id == QLatin1String("explorer.rename")) explorer_->RenameCurrent();
            else if (Id == QLatin1String("explorer.recycle")) explorer_->DeleteCurrent(false);
            else if (Id == QLatin1String("explorer.delete")) explorer_->DeleteCurrent(true);
            else if (Id == QLatin1String("explorer.copyPath")) explorer_->CopyCurrentPath(false);
            else if (Id == QLatin1String("explorer.copyRelativePath")) explorer_->CopyCurrentPath(true);
            else if (Id == QLatin1String("explorer.newFile")) explorer_->NewFile();
            else if (Id == QLatin1String("explorer.newFolder")) explorer_->NewFolder();
            else if (Id == QLatin1String("explorer.collapseAll")) explorer_->CollapseAll();
            else if (Id == QLatin1String("explorer.refresh")) explorer_->Refresh();
        });
    }
    if (recent_) connect(recent_, &RecentDocumentStore::Changed, this, &DocumentWorkspaceWidget::refreshExplorerRecent);
    if (!explorer_) return;
    explorer_->SetShortcutText([this](const QString& Id) {
        auto* Action = findChild<QAction*>(Id, Qt::FindDirectChildrenOnly);
        return Action ? Action->shortcut().toString(QKeySequence::NativeText) : QString();
    });
    connect(explorer_, &ExplorerPanel::OpenRequested, this, &DocumentWorkspaceWidget::openFromExplorer);
    connect(explorer_, &ExplorerPanel::OpenFolderRequested, this, &DocumentWorkspaceWidget::showOpenFolderDialog);
    connect(explorer_, &ExplorerPanel::OpenWorkspaceRequested, this, [this](const QString& Folder) { openInEditor(Folder, true); });
    connect(explorer_, &ExplorerPanel::EditInEditorRequested, this, [this](const QString& Path) { openInEditor(Path, false); });
    connect(explorer_, &ExplorerPanel::OpenFolderInEditorRequested, this, [this](const QString& Folder) { openInEditor(Folder, true); });
    connect(explorer_, &ExplorerPanel::RevealRemoteRequested, this, [this](const QString& Folder) {
        if (!QProcess::startDetached(QCoreApplication::applicationDirPath() + "/HyperCommander.exe", {"--config-dir", DocumentConfigDirectory(), Folder}))
            ShowShellError(tr("HyperCommander를 열지 못했습니다."));
    });
    connect(explorer_, &ExplorerPanel::FindInFolderRequested, this, [this](const QString& Folder) { openSearch(false, Folder); });
    connect(explorer_, &ExplorerPanel::BuildRequested, this, [this](const QString& Folder) {
        // 그 프로젝트의 reST 문서로 빌드한다: 열린 것이 있으면 그것, 없으면 루트 문서(index.rst)를 연다.
        std::shared_ptr<Tab> Target;
        for (const auto& Each : documents_) if (!Each->closed_ && Each->pane_ && Each->pane_->IsRst() && workspace::IsInside(Each->path_, Folder, false)) { Target = Each; break; }
        const auto Missing = [this] { ShowShellError(tr("빌드할 문서를 찾지 못했습니다. 프로젝트의 reST 문서를 연 뒤 빌드하십시오.")); };
        if (!Target && RemotePath(Folder)) {
            if (!remoteState_ || !remoteScan_) return;
            const auto Index = remote::Uri(*remote::Child(*remote::Parse(Folder), "index.rst"));
            EndpointSource(remoteState_->server_).Stat(this, {Index}, remoteScan_->get_token(), [this, Index, Folder, Missing](const explorer::RemotePage& Page) {
                if (Page.items_.empty() || Page.items_.front().folder_) return Missing();
                buildWhenLoaded(find(open(Index, false, {}, false)["documentId"].toString()), Folder);
            });
            return;
        }
        if (!Target) {
            const auto Index = QDir(Folder).filePath(QStringLiteral("index.rst"));
            if (!QFileInfo(Index).isFile()) return Missing();
            Target = find(open(Index, false, {}, false)["documentId"].toString());
        }
        buildWhenLoaded(Target, Folder);
    });
    connect(explorer_, &ExplorerPanel::RenameRequested, this, &DocumentWorkspaceWidget::explorerRename);
    connect(explorer_, &ExplorerPanel::Created, this, [this](const QString& Path, bool Folder) {
        if (Folder || hosted_) return;
        // 새 파일은 이름을 정하면 바로 연다.
        openFromExplorer(Path, false);
    });
    connect(explorer_, &ExplorerPanel::NoticeAction, this, [this](const QString& Id, int Index) {
        if (Id == QLatin1String("ancestorOpened")) { if (Index == 0) undoAncestorWorkspace(); else openRemainingSessionDocuments(); }
        else if (Id == QLatin1String("sessionPending") && Index == 0) openRemainingSessionDocuments();
        else if (Id == QLatin1String("alreadyOpen") || Id == QLatin1String("stateFallback") || Id == QLatin1String("mreImported")) explorer_->HideNotice(Id);
    });
    connect(explorer_, &ExplorerPanel::PickChosen, this, [this](int Index, bool Remember) {
        if (Index < 0 || Index >= ancestorPicks_.size()) return;
        const auto Pick = ancestorPicks_[Index]; ancestorPicks_.clear();
        if (Remember && !Pick.rememberKey_.isEmpty()) {
            auto Choices = AncestorChoices(appliedPreferences_);
            Choices.insert(Pick.rememberKey_, Pick.root_.isEmpty() ? QStringLiteral("none") : Pick.root_);
            StoreAncestorChoices(Choices); refreshPreferences();
        }
        if (!Pick.root_.isEmpty()) openAncestor(Pick.root_, Pick.file_, QStringLiteral("plain"));
    });
    connect(explorer_, &ExplorerPanel::StateChanged, this, &DocumentWorkspaceWidget::scheduleWorkspaceSave);
    connect(explorer_, &ExplorerPanel::SettingChanged, this, [this](const QString& Key, bool Value) {
        RememberSetting(QStringLiteral("explorer/") + Key, Value); refreshPreferences();
    });
    connect(explorer_, &ExplorerPanel::ShowSettingsRequested, this, [this] { showPreferences(); if (preferences_) preferences_->ShowPage(QStringLiteral("explorer")); });
}
void DocumentWorkspaceWidget::refreshExplorer()
{
    if (!explorer_) return;
    const auto Current = active();
    QList<ExplorerPanel::OpenDocument> Open; QStringList Parts;
    // SSH 는 문서를 여는 인증이 끝난 뒤에만 그 서버의 폴더를 읽는다. 탐색기가 따로 묻지 않는다.
    const auto Reachable = [](const Tab& Each) {
        const auto& Doc = Each.remote_;
        return Doc && (Doc->server_.client_ || (Doc->server_.peer_ && !Doc->pipe_.isEmpty())) && (!Doc->open_ || (Doc->open_->result_.isFinished() && Doc->open_->result_.result().kind_ == remote::Kind::Response));
    };
    // 복구 사본 · 새 문서 · 제공자 사본은 디스크의 자리가 아니다.
    const auto Real = [&Reachable](const std::shared_ptr<Tab>& Each) { return !Each->closed_ && (!RemotePath(Each->path_) || Reachable(*Each)) && !Each->path_.isEmpty() && Each->temporarySource_.isEmpty() && !Each->recovered_ && !Each->broker_ && Each->sourceToken_.isEmpty(); };
    for (const auto& Each : documents_) {
        if (!Real(Each)) continue;
        const bool Dirty = Each->Dirty();
        Open.append({Each->path_, Dirty}); Parts.append(Each->path_ + (Dirty ? QStringLiteral("*") : QString()));
    }
    const auto ActivePath = Current && Real(Current) ? Current->path_ : QString();
    const auto Doc = RemotePath(ActivePath) ? Current->remote_ : nullptr;
    if (Doc && !remoteState_ && remoteBase_.lock() != Doc) {
        remoteBase_ = Doc;
        ExplorerPanel::Place Base;
        Base.root_ = explorer::RemoteRootOf(Doc->path_); Base.name_ = Doc->name_; Base.peer_ = Doc->server_.peer_; Base.charset_ = Doc->server_.charset_;
        if (Doc->server_.peer_) Base.source_ = PeerSource(Doc->server_.id_);
        else Base.source_ = std::make_shared<EndpointSource>(Doc->server_, Doc->open_ ? std::optional(Doc->open_->result_) : std::nullopt);
        explorer_->SetRemoteBase(Base);
    }
    const auto Signature = Parts.join(QLatin1Char('\n')) + QLatin1Char('\n') + ActivePath + QLatin1Char('\n') + workspaceRoot_;
    if (Signature == explorerSignature_) return;
    explorerSignature_ = Signature;
    explorer_->SetOpenDocuments(Open);
    if (Doc) { if (const auto Folder = remote::Parent(*remote::Parse(ActivePath))) explorer_->SetDocumentFolder(remote::Uri(*Folder)); }
    else if (!ActivePath.isEmpty()) explorer_->SetDocumentFolder(QFileInfo(ActivePath).absolutePath());
    else if (documents_.empty()) explorer_->SetDocumentFolder({});
    explorer_->SetActiveDocument(ActivePath);
    scheduleWorkspaceSave();
}
void DocumentWorkspaceWidget::refreshExplorerRecent()
{
    if (!explorer_ || !recent_) return;
    QList<ExplorerPanel::RecentWorkspace> Items;
    for (const auto& Entry : recent_->Entries()) {
        if (Entry.kind_ != QLatin1String("folder")) continue;
        Items.append({Entry.path_, folderName(Entry.path_)});
        if (Items.size() == 5) break;
    }
    explorer_->SetRecentWorkspaces(Items);
}
void DocumentWorkspaceWidget::applyExplorerPreferences()
{
    if (!explorer_) return;
    ExplorerPanel::Settings Value;
    const auto Bool = [this](const char* Key) { return PreferenceValue(appliedPreferences_, QStringLiteral("explorer/") + QLatin1String(Key)).toBool(); };
    Value.autoReveal_ = Bool("autoReveal"); Value.showAllFiles_ = Bool("showAllFiles"); Value.showHidden_ = Bool("showHidden");
    Value.showAllDrives_ = Bool("showAllDrives"); Value.showComputers_ = Bool("showComputers"); Value.confirmRecycle_ = Bool("confirmRecycle");
    for (const auto& Name : PreferenceValue(appliedPreferences_, QStringLiteral("explorer/excludedFolders")).toString().split(QLatin1Char(';'), Qt::SkipEmptyParts))
        if (const auto Trimmed = Name.trimmed(); !Trimmed.isEmpty()) Value.excluded_.append(Trimmed);
    for (const auto Suffix : DocumentExtensions) Value.openableSuffixes_.append(QString::fromLatin1(Suffix.data(), qsizetype(Suffix.size())));
    if (const auto Font = PreferenceValue(appliedPreferences_, QStringLiteral("explorer/font")).toString(); !Font.isEmpty()) Value.font_.fromString(Font);
    else Value.font_ = QFont();
    explorer_->ApplySettings(Value);
    refreshExplorerRecent();
}
QString DocumentWorkspaceWidget::activeDocumentFolder() const
{
    const auto Tab = active();
    if (!Tab || Tab->closed_ || Tab->recovered_ || !Tab->temporarySource_.isEmpty()) return {};
    // F3로 연 문서는 임시 사본 대신 호스트가 알려 준 원본 파일이나 압축 파일의 위치를 쓴다.
    const QFileInfo File(Tab->broker_ || !Tab->sourceToken_.isEmpty() ? Tab->readingPath_ : Tab->path_);
    return File.isAbsolute() ? File.absolutePath() : QString();
}
void DocumentWorkspaceWidget::showOpenFolderDialog()
{
    if (hosted_ && !explorer_) return;
    auto Start = activeDocumentFolder();
    if (Start.isEmpty())
        Start = !workspaceRoot_.isEmpty() ? QFileInfo(workspaceRoot_).absolutePath() : explorer_ ? explorer_->DocumentFolder() : QString();
    // Windows 폴더 창은 원격 위치를 모른다.
    if (RemotePath(Start) || RemotePath(workspaceRoot_)) Start.clear();
    auto* Dialog = new QFileDialog(this, tr("폴더 열기"), Start);
    Dialog->setFileMode(QFileDialog::Directory); Dialog->setOption(QFileDialog::ShowDirsOnly, true);
    connect(Dialog, &QFileDialog::fileSelected, this, [this](const QString& Folder) { if (!Folder.isEmpty()) openInEditor(Folder, true); });
    OpenFileDialog(Dialog);
}
bool DocumentWorkspaceWidget::OpenWorkspace(const QString& Path, WorkspaceOrigin Origin)
{
    if (hosted_ || Path.isEmpty()) return false;
    if (RemotePath(Path)) return openRemoteWorkspace(Path, Origin);
    if (folderOpen_) { folderOpen_->request_stop(); folderOpen_.reset(); }
    const auto Root = workspace::NormalizeRoot(QFileInfo(Path).absoluteFilePath());
    // Older profiles may have recorded the private recovery store as a workspace.
    // HotExit can still reopen its documents without binding the window to that folder.
    if (workspace::IsInside(Root, recoveryRoot_, false)) {
        if (Origin == WorkspaceOrigin::User) ShowShellError(tr("자동 복구 폴더는 작업공간으로 열 수 없습니다."));
        return false;
    }
    if (!QFileInfo(Root).isDir()) { ShowShellError(tr("폴더를 찾을 수 없습니다: %1").arg(QDir::toNativeSeparators(Root))); return false; }
    if (workspace::SamePath(Root, workspaceRoot_)) {
        if (explorerTool_) { explorerTool_->toggleView(true); explorerTool_->bringToFront(); }
        return true;
    }
    // 같은 폴더는 프로세스 안에서 한 창에만: 그 창을 앞으로 가져오고 알린다.
    if (auto* Owner = qobject_cast<DocumentWorkspaceWidget*>(workspace::Registry::Instance().WindowFor(Root)); Owner && Owner != this) {
        auto* Window = Owner->window(); if (Window->isMinimized()) Window->showNormal();
        Window->raise(); Window->activateWindow();
        if (Owner->explorer_) Owner->explorer_->ShowNotice(QStringLiteral("alreadyOpen"), fm::ui::Banner::Info, tr("이 창에 이미 열려 있는 워크스페이스입니다"), QDir::toNativeSeparators(Root));
        return true;
    }
    // 이 창에 다른 워크스페이스가 있으면 새 창에 연다(지금 창의 탭은 닫지 않는다).
    if (!workspaceRoot_.isEmpty()) {
        if (const auto& Handler = WindowRequestHandler()) return Handler(Root, {});
        if (!CloseWorkspace()) return false;
    }
    return bindWorkspace(Root, Origin);
}
bool DocumentWorkspaceWidget::openRemoteWorkspace(const QString& Root, WorkspaceOrigin Origin, bool BindOnly, const QString& File)
{
    if (workspaceRoot_ == Root) return true;
    if (auto* Owner = qobject_cast<DocumentWorkspaceWidget*>(workspace::Registry::Instance().WindowFor(Root)); Owner && Owner != this) {
        auto* Window = Owner->window(); if (Window->isMinimized()) Window->showNormal();
        Window->raise(); Window->activateWindow();
        if (Owner->explorer_) Owner->explorer_->ShowNotice(QStringLiteral("alreadyOpen"), fm::ui::Banner::Info, tr("이 창에 이미 열려 있는 워크스페이스입니다"), displayPath(Root));
        return true;
    }
    if (!workspaceRoot_.isEmpty() && !CloseWorkspace()) return false;
    if (folderOpen_) folderOpen_->request_stop();
    auto Cancel = folderOpen_ = std::make_shared<std::stop_source>();
    auto Doc = RemoteDocument::Start(this, Root, {}, Cancel->get_token());
    if (!Doc) return false;
    auto State = std::make_shared<RemoteWorkspaceState>();
    State->root_ = Root;
    struct Result { std::optional<workspace::State> state_; QString code_; };
    auto* Watcher = new QFutureWatcher<Result>(this);
    connect(Watcher, &QFutureWatcherBase::finished, this, [this, Doc, State, Watcher, Cancel, Origin, BindOnly, File] {
        auto Loaded = Watcher->result(); Watcher->deleteLater();
        if (Cancel->stop_requested() || folderOpen_ != Cancel) return;
        folderOpen_.reset();
        if (!Loaded.state_) {
            ShowShellError(tr("%1의 폴더를 열 수 없습니다: %2").arg(Doc->name_, hc::ui::DescribeDocumentError(Loaded.code_).Summary()));
            return;
        }
        if (!workspaceRoot_.isEmpty()) return;
        // 상대 폴더에 있던 상태는 자료로만 쓴다. 이 폴더 밖의 위치와 다른 설정은 받지 않는다.
        auto& Previous = *Loaded.state_;
        Previous.documents_.removeIf([&](const auto& Entry) { return !RemotePath(Entry.path_) || !workspace::IsInside(Entry.path_, State->root_, false); });
        Previous.explorer_.expanded_ = Previous.explorer_.expanded_.mid(0, 256);
        Previous.findInFiles_ = {}; Previous.extra_ = {};
        remoteState_ = State;
        if (explorer_) {
            ExplorerPanel::Place Base;
            Base.root_ = explorer::RemoteRootOf(State->root_); Base.name_ = Doc->name_; Base.peer_ = Doc->server_.peer_; Base.charset_ = Doc->server_.charset_;
            Base.source_ = std::make_shared<EndpointSource>(Doc->server_, Doc->open_ ? std::optional(Doc->open_->result_) : std::nullopt);
            explorer_->SetRemoteBase(Base);
        }
        {
            const QScopedValueRollback Guard(bindOnly_, BindOnly);
            if (!bindWorkspace(State->root_, Origin, Previous)) { remoteState_.reset(); return; }
        }
        refreshExplorer();
        if (Origin == WorkspaceOrigin::Ancestor) ancestorOpened(File);
    });
    Watcher->setFuture(QtConcurrent::run([Doc, State, Store = workspaceStore(), Cancel]() -> Result {
        State->server_ = Doc->server_;
        if (Doc->open_) {
            const auto Reply = Doc->open_->result_.result();
            if (Reply.kind_ != remote::Kind::Response) {
                const auto Why = remote::Error::Parse(Reply.Fields());
                return {{}, Why ? Why->code_ : QStringLiteral("link.failed")};
            }
            State->server_.generation_ = Reply.Fields().value(2).toInteger();
        }
        storage::OperationContext Context; Context.stopToken_ = Cancel->get_token();
        const auto Folder = State->server_.Stat(*remote::Parse(State->root_), Context);
        if (!Folder.HasValue()) return {{}, QString::fromStdString(Folder.Failure().code_)};
        if (!Folder.Value().directory_) return {{}, QStringLiteral("name.invalid")};
        return {State->Load(Store), {}};
    }));
    return true;
}
bool DocumentWorkspaceWidget::CloseWorkspace()
{
    if (workspaceRoot_.isEmpty()) return true;
    saveWorkspace();
    // 지금의 닫기 확인을 거친다. 취소하거나 저장이 이어지면 워크스페이스는 그대로 둔다.
    while (!documents_.empty()) {
        const auto Count = documents_.size(); closeTab(int(Count - 1));
        if (documents_.size() == Count) return false;
    }
    RememberSetting(QStringLiteral("workspace/lastRoot"), QString());
    unbindWorkspace();
    return true;
}
bool DocumentWorkspaceWidget::bindWorkspace(const QString& Root, WorkspaceOrigin Origin, const std::optional<workspace::State>& Remote)
{
    if (!workspace::Registry::Instance().Bind(Root, this)) return false;
    // 빈 창(상위 찾기는 방금 연 파일만 있는 창도)이면 지난 세션 문서까지 되살린다.
    const bool Empty = documents_.empty() || (Origin == WorkspaceOrigin::Ancestor && documents_.size() == 1);
    workspaceRoot_ = Root; workspaceFallbackNotified_ = false; pendingSession_.reset(); autoRestoredPaths_.clear();
    workspaceExtra_ = {}; workspaceFind_ = {}; explorerSignature_.clear();
    if (explorer_) { explorer_->HidePick(); explorer_->HideNotice(); explorer_->SetWorkspace(Root, folderName(Root)); }
    ancestorPicks_.clear(); ++ancestorGeneration_;
    if (auto* Close = findChild<QAction*>("workspace.close", Qt::FindDirectChildrenOnly)) Close->setEnabled(true);
    // 상태: 폴더 · 프로필 가운데 새 쪽. 없으면 MRE 세션을 한 번 가져온다(MRE 파일은 그대로 둔다).
    const auto Loaded = Remote ? workspace::LoadResult{} : workspaceStore().Load(Root);
    std::optional<workspace::State> State; bool Imported = false;
    if (Remote) State = Remote;
    else if (Loaded.found_) State = Loaded.state_;
    else if (PreferenceValue(appliedPreferences_, QStringLiteral("workspace/importMultiRoot")).toBool())
        if (auto Session = workspace::ImportMultiRoot(Root)) { State = std::move(Session); Imported = true; }
    const bool Layout = !Remote && PreferenceValue(appliedPreferences_, QStringLiteral("workspace/restoreLayout")).toBool();
    if (State) {
        workspaceExtra_ = State->extra_; workspaceFind_ = State->findInFiles_;
        if (Empty && !bindOnly_ && Origin != WorkspaceOrigin::HotExit) restoreWorkspaceDocuments(*State, Layout);
        else {
            // 묶기만: 탐색기 · (아직 문서가 없으면) 배치. 지난 세션 문서는 ‘모두 열기’ 로 넘긴다.
            const QScopedValueRollback Guard(workspaceRestoring_, true);
            if (Layout && documents_.empty() && !State->dockLayout_.isEmpty() && State->dockVersion_ == DockLayoutVersion) docks_->restoreState(State->dockLayout_, DockLayoutVersion);
            if (explorer_) explorer_->RestoreExpansion(State->explorer_.expanded_, State->explorer_.selected_, State->explorer_.topItem_);
            if (Origin != WorkspaceOrigin::HotExit && !State->documents_.isEmpty()) pendingSession_ = State;
        }
    }
    if (explorer_) {
        if (Loaded.found_ && Loaded.state_.newerSchema_)
            explorer_->ShowNotice(QStringLiteral("newerSchema"), fm::ui::Banner::Warn, tr("더 새 판이 저장한 워크스페이스 상태입니다"),
                tr("읽기만 하고 덮어쓰지 않습니다. 이 창의 상태는 저장되지 않습니다."));
        else if (Imported)
            explorer_->ShowNotice(QStringLiteral("mreImported"), fm::ui::Banner::Info, tr("MultiRootRestCPP 세션을 가져왔습니다"),
                tr("%1 은(는) 그대로 둡니다.").arg(QDir::toNativeSeparators(workspace::MultiRootSessionPath(Root))));
        else if (pendingSession_ && Origin != WorkspaceOrigin::Ancestor)
            explorer_->ShowNotice(QStringLiteral("sessionPending"), fm::ui::Banner::Info, tr("지난 세션 문서 %1개").arg(pendingSession_->documents_.size()),
                tr("이 창에 이미 문서가 있어 지난 세션 문서는 열지 않았습니다."), {tr("모두 열기")});
    }
    recordRecentWorkspace(Root);
    // 원격 폴더는 다음에 시작할 때 스스로 접속하지 않도록 마지막 워크스페이스로 기억하지 않는다.
    if (Remote) scanRemoteProjects();
    else { RememberSetting(QStringLiteral("workspace/lastRoot"), Root); scanWorkspaceProjects(); }
    updateTitle(); update();
    // 처음 연 폴더도 다음부터 워크스페이스로 보이게 상태 파일을 만든다(상태 위치 설정을 따름).
    if (Origin != WorkspaceOrigin::HotExit) saveWorkspace();
    return true;
}
void DocumentWorkspaceWidget::unbindWorkspace()
{
    workspace::Registry::Instance().Unbind(this);
    remoteState_.reset();
    if (remoteScan_) remoteScan_->request_stop();
    workspaceRoot_.clear(); pendingSession_.reset(); autoRestoredPaths_.clear(); workspaceExtra_ = {}; workspaceFind_ = {};
    ancestorPicks_.clear(); explorerSignature_.clear();
    if (workspaceSave_) workspaceSave_->stop();
    if (explorer_) { explorer_->HideNotice(); explorer_->HidePick(); explorer_->SetSphinxRoots({}); explorer_->SetWorkspace({}); }
    if (auto* Close = findChild<QAction*>("workspace.close", Qt::FindDirectChildrenOnly)) Close->setEnabled(false);
    updateTitle(); update();
}
void DocumentWorkspaceWidget::restoreWorkspaceDocuments(const workspace::State& State, bool Layout)
{
    const QScopedValueRollback Guard(workspaceRestoring_, true);
    // 배치와 창 위치는 문서가 없을 때만(문서 도크 ID 는 세션마다 다르다).
    if (Layout && documents_.empty()) {
        if (!State.dockLayout_.isEmpty() && State.dockVersion_ == DockLayoutVersion) docks_->restoreState(State.dockLayout_, DockLayoutVersion);
        if (!State.geometry_.isEmpty() && !parentWidget()) hc::ui::RestoreWindowGeometry(*this, State.geometry_);
    }
    const auto Current = active();
    QStringList Opened;
    for (const auto& Entry : State.documents_) {
        if (!RemotePath(Entry.path_) && !QFileInfo(Entry.path_).isFile()) continue;
        if (std::any_of(documents_.cbegin(), documents_.cend(), [&Entry](const auto& Each) { return workspace::SamePath(Each->path_, Entry.path_); })) continue;
        const auto Epub = Entry.view_[QStringLiteral("epub")].toObject();
        const bool EpubEdit = Entry.kind_ == QLatin1String("epub") && Epub[QStringLiteral("mode")].toString() == QLatin1String("edit");
        const auto Reply = EpubEdit ? OpenForEpubEdit(Entry.path_, Epub[QStringLiteral("locator")].toString()) : open(Entry.path_, false, {}, false);
        if (Reply.contains("error")) { if (Reply["error"].toString() == QLatin1String("document-workspace-limit")) break; continue; }
        auto Tab = find(Reply["documentId"].toString()); if (!Tab) continue;
        if (Entry.position_) {
            const auto& Position = *Entry.position_;
            if (Position.IsLineColumn()) Tab->openLine_ = Position.caretLine_;
            else if (Position.caret_ >= 0) {
                TextRecoveryState Text;
                Text.anchor_ = qMax<qint64>(0, Position.anchor_ < 0 ? Position.caret_ : Position.anchor_); Text.caret_ = Position.caret_;
                Text.firstLine_ = qMax(0, Position.firstLine_); Text.firstSubLine_ = qMax(0, Position.firstSubLine_); Text.xOffset_ = qMax(0, Position.xOffset_);
                Tab->cleanRestoreState_ = Text;
            }
        }
        if (Entry.kind_ == QLatin1String("pdf") && Entry.view_[QStringLiteral("pdf")].isObject()) Tab->restorePosition_ = Entry.view_[QStringLiteral("pdf")].toObject();
        else if (Entry.kind_ == QLatin1String("epub") && !EpubEdit && !Epub[QStringLiteral("locator")].toString().isEmpty())
            Tab->restorePosition_ = QJsonObject{{"locator", Epub[QStringLiteral("locator")].toString()}};
        if (const auto Mode = Entry.view_[QStringLiteral("mode")].toString(); !Mode.isEmpty()) {
            RecentDocument Restore; Restore.path_ = Entry.path_; Restore.markdownView_ = Mode; Tab->restore_ = Restore;
        }
        Opened.append(Entry.path_);
    }
    // 활성 문서: 빈 창이면 지난 세션의 것, 아니면(상위 찾기) 방금 연 문서를 둔다.
    if (Current) activate(Current);
    else for (const auto& Each : documents_) if (!State.active_.isEmpty() && workspace::SamePath(Each->path_, State.active_)) { activate(Each); break; }
    if (explorer_) explorer_->RestoreExpansion(State.explorer_.expanded_, State.explorer_.selected_, State.explorer_.topItem_);
    autoRestoredPaths_ = Opened;
}
void DocumentWorkspaceWidget::scheduleWorkspaceSave()
{
    if (workspaceRoot_.isEmpty() || workspaceRestoring_ || closingWorkspace_ || !workspaceSave_) return;
    workspaceSave_->start();
}
workspace::Store DocumentWorkspaceWidget::workspaceStore() const
{
    return workspace::Store(QFileInfo(settingsPath_).absolutePath());
}
workspace::State DocumentWorkspaceWidget::captureWorkspace() const
{
    workspace::State State;
    State.root_ = workspaceRoot_; State.savedAt_ = QDateTime::currentDateTimeUtc(); State.extra_ = workspaceExtra_;
    State.findInFiles_ = searchPanel_ ? searchPanel_->Context() : workspaceFind_;
    for (const auto& Each : documents_) {
        if (Each->closed_ || Each->path_.isEmpty() || !Each->temporarySource_.isEmpty() || Each->recovered_ || Each->broker_ || !Each->sourceToken_.isEmpty() || !Each->pane_) continue;
        workspace::DocumentEntry Entry; Entry.path_ = Each->path_; Entry.kind_ = Each->pane_->ViewId();
        Entry.outside_ = !workspace::IsInside(Each->path_, workspaceRoot_, false);
        if (!Each->loading_) {
            QByteArray Unused;
            if (const auto Text = Each->pane_->CaptureTextRecovery(Unused, false)) {
                workspace::Position Position;
                Position.anchor_ = Text->anchor_; Position.caret_ = Text->caret_; Position.firstLine_ = int(Text->firstLine_);
                Position.firstSubLine_ = int(Text->firstSubLine_); Position.xOffset_ = int(Text->xOffset_);
                Entry.position_ = Position;
            }
            const auto View = Each->pane_->ViewState();
            if (Each->pane_->ViewId() == QLatin1String("pdf")) Entry.view_[QStringLiteral("pdf")] = Each->pane_->PdfPosition();
            if (Each->pane_->IsMarkdown()) Entry.view_[QStringLiteral("mode")] = View["markdown"].toObject()["mode"].toString();
            if (Each->pane_->IsRst()) Entry.view_[QStringLiteral("mode")] = View["rst"].toObject()["mode"].toString();
            if (Each->pane_->IsEpub()) Entry.view_[QStringLiteral("epub")] = QJsonObject{{"mode", Each->pane_->IsEpubEditing() ? "edit" : "read"},
                {"locator", View["epub"].toObject()["locator"].toString()}};
        } else if (Each->cleanRestoreState_) {
            // 아직 읽는 중: 되살릴 위치를 그대로 남긴다.
            workspace::Position Position; const auto& Text = *Each->cleanRestoreState_;
            Position.anchor_ = Text.anchor_; Position.caret_ = Text.caret_; Position.firstLine_ = int(Text.firstLine_);
            Position.firstSubLine_ = int(Text.firstSubLine_); Position.xOffset_ = int(Text.xOffset_);
            Entry.position_ = Position;
        }
        State.documents_.append(Entry);
    }
    if (const auto Current = active(); Current && Current->temporarySource_.isEmpty()) State.active_ = Current->path_;
    if (explorer_) { State.explorer_.expanded_ = explorer_->ExpandedPaths(); State.explorer_.selected_ = explorer_->SelectedPath(); State.explorer_.topItem_ = explorer_->TopPath(); }
    if (docks_ && PreferenceValue(appliedPreferences_, QStringLiteral("workspace/restoreLayout")).toBool()) {
        State.dockLayout_ = docks_->saveState(DockLayoutVersion); State.dockVersion_ = DockLayoutVersion;
        if (!parentWidget()) State.geometry_ = saveGeometry();
    }
    return State;
}
void DocumentWorkspaceWidget::saveWorkspace()
{
    if (workspaceRoot_.isEmpty() || workspaceRestoring_ || hosted_) return;
    if (workspaceSave_) workspaceSave_->stop();
    const auto Preferred = PreferenceValue(appliedPreferences_, QStringLiteral("workspace/stateLocation")).toString() == QLatin1String("profile")
        ? workspace::Location::Profile : workspace::Location::Folder;
    if (remoteState_) {
        auto State = captureWorkspace();
        auto *Watcher = new QFutureWatcher<bool>(this);
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Bound = remoteState_] {
            Watcher->deleteLater();
            if (Watcher->result() || Bound != remoteState_ || !explorer_ || std::exchange(workspaceFallbackNotified_, true)) return;
            explorer_->ShowNotice(QStringLiteral("stateFallback"), fm::ui::Banner::Info, tr("워크스페이스 상태를 설정 폴더에 저장했습니다"),
                tr("%1 에 쓸 수 없어 이 PC의 설정 폴더에 저장합니다.").arg(displayPath(Bound->root_)));
        });
        Watcher->setFuture(QtConcurrent::run([Bound = remoteState_, Store = workspaceStore(), State, Preferred]() {
            return Bound->Save(Store, State, Preferred);
        }));
        return;
    }
    const auto Result = workspaceStore().Save(workspaceRoot_, captureWorkspace(), Preferred);
    workspace::MarkerCache::Instance().Invalidate(workspaceRoot_);
    if (!explorer_) return;
    if (Result.fellBack_ && !std::exchange(workspaceFallbackNotified_, true))
        explorer_->ShowNotice(QStringLiteral("stateFallback"), fm::ui::Banner::Info, tr("워크스페이스 상태를 설정 폴더에 저장했습니다"),
            tr("%1 에 쓸 수 없어 설정 폴더의 workspaces 에 저장합니다.").arg(QDir::toNativeSeparators(workspace::Store::FolderStatePath(workspaceRoot_))));
    else if (!Result.ok_ && Result.error_ != QLatin1String("newer-schema") && !std::exchange(workspaceFallbackNotified_, true))
        explorer_->ShowNotice(QStringLiteral("stateFailed"), fm::ui::Banner::Warn, tr("워크스페이스 상태를 저장하지 못했습니다"), Result.error_);
}
void DocumentWorkspaceWidget::buildWhenLoaded(const std::shared_ptr<Tab>& Target, const QString& Folder)
{
    if (!Target) return;
    activate(Target);
    auto* Wait = new QTimer(this); Wait->setInterval(50); auto Attempts = std::make_shared<int>(0);
    connect(Wait, &QTimer::timeout, this, [this, Wait, Id = Target->id_, Folder, Attempts] {
        auto Current = find(Id); if (!Current || ++*Attempts > 600) { Wait->deleteLater(); return; }
        if (Current->loading_) return;
        Wait->deleteLater();
        // 다른 PC 의 프로젝트는 그 PC 가 빌드하고 기록만 보내온다.
        const auto Doc = RemotePath(Folder) ? Current->remote_ : nullptr;
        const bool Started = Doc ? Current->pane_->BuildRemoteProject({Doc->server_.client_, Doc->server_.id_, Doc->name_, Folder})
            : !RemotePath(Folder) && Current->pane_->RunViewCommand(QStringLiteral("rst.buildProject"));
        if (!Started) ShowShellError(tr("이 문서에서는 프로젝트를 빌드할 수 없습니다."));
    });
    Wait->start();
}
void DocumentWorkspaceWidget::scanRemoteProjects()
{
    remoteScan_ = std::make_shared<std::stop_source>();
    if (!explorer_ || !remoteState_ || !remoteState_->server_.peer_) return;
    // 그 PC 에서 빌드할 수 있을 때만 Sphinx 폴더를 표시한다. conf.py 는 그 PC 가 찾아 위치만 보낸다.
    const auto Bound = remoteState_;
    auto Call = Bound->server_.client_->Submit({"peer.status", Bound->server_.id_, 0, 10000});
    Call.result_.then(this, [this, Bound, Stop = remoteScan_->get_token()](const remote::Frame& Reply) {
        if (Stop.stop_requested() || !explorer_ || Reply.kind_ != remote::Kind::Response
            || !Reply.Fields().value(2).toArray().contains(QStringLiteral("shell.build"))) return;
        const auto Roots = std::make_shared<QStringList>();
        explorer::RemoteOptions Options;
        Options.excluded_ = explorer_->CurrentSettings().excluded_;
        EndpointSource(Bound->server_).Find(this, Bound->root_, QStringLiteral("conf.py"), Options, Stop, [this, Bound, Roots](const explorer::RemoteFindPage& Page) {
            for (const auto& Item : Page.items_) {
                auto Names = Item.relative_.split(QLatin1Char('/'), Qt::SkipEmptyParts);
                if (Item.folder_ || Names.isEmpty() || Names.takeLast().compare(QLatin1String("conf.py"), Qt::CaseInsensitive) != 0) continue;
                auto Folder = remote::Parse(Bound->root_);
                for (const auto& Name : Names) if (Folder) Folder = remote::Child(*Folder, Name.toUtf8());
                if (Folder) Roots->append(remote::Uri(*Folder));
            }
            if (Page.end_ && explorer_) explorer_->SetSphinxRoots(*Roots);
        });
    });
}
void DocumentWorkspaceWidget::scanWorkspaceProjects()
{
    if (workspaceRoot_.isEmpty() || !explorer_) return;
    const auto Root = workspaceRoot_;
    // 캐시(projects.json, MRE 와 같은 형식)를 먼저 보이고, 스캔이 끝나면 바꾼다.
    QStringList Cached;
    for (const auto& Record : workspace::ReadProjectsCache(Root)) Cached.append(QFileInfo(Record.confPath_).absolutePath());
    explorer_->SetSphinxRoots(Cached);
    // 상태를 프로필에 두는 설정이면 폴더에 아무것도 만들지 않는다.
    const bool WriteCache = PreferenceValue(appliedPreferences_, QStringLiteral("workspace/stateLocation")).toString() != QLatin1String("profile");
    auto* Watcher = new QFutureWatcher<QList<workspace::ProjectRecord>>(this);
    connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Root] {
        const auto Projects = Watcher->result(); Watcher->deleteLater();
        if (!explorer_ || !workspace::SamePath(Root, workspaceRoot_)) return;
        QStringList Roots; for (const auto& Each : Projects) Roots.append(QFileInfo(Each.confPath_).absolutePath());
        explorer_->SetSphinxRoots(Roots);
    });
    Watcher->setFuture(QtConcurrent::run([Root, WriteCache] {
        QList<workspace::ProjectRecord> Records;
        for (const auto& Project : hc::rst::ProjectScanner(hc::rst::toPath(Root)).scan()) {
            workspace::ProjectRecord Record;
            Record.projectId_ = QString::fromStdWString(Project.projectId); Record.rootPath_ = hc::rst::toQString(Project.rootPath);
            Record.confPath_ = hc::rst::toQString(Project.confPath); Record.sourcePath_ = hc::rst::toQString(Project.sourcePath);
            Record.rootDoc_ = QString::fromStdString(Project.rootDoc); Record.buildPath_ = hc::rst::toQString(Project.buildPath);
            Record.mystMarkdown_ = Project.mystMarkdown;
            Records.append(Record);
        }
        if (WriteCache && Records != workspace::ReadProjectsCache(Root)) workspace::WriteProjectsCache(Root, Records);
        return Records;
    }));
}
void DocumentWorkspaceWidget::recordRecentWorkspace(const QString& Root)
{
    if (!recent_ || !PreferenceValue(appliedPreferences_, QStringLiteral("recent/enabled")).toBool()) return;
    RecentDocument Document;
    Document.path_ = Root; Document.kind_ = QStringLiteral("folder"); Document.viewId_ = QStringLiteral("folder"); Document.openedAt_ = QDateTime::currentDateTime();
    recent_->Record(std::move(Document));
}
QJsonObject DocumentWorkspaceWidget::openByUser(const QString& Path, const QString& AncestorMode)
{
    const auto Reply = open(Path, false, {}, false);
    if (!hosted_ && !Reply.contains("error") && !Reply["duplicate"].toBool()) considerAncestors(Path, AncestorMode);
    return Reply;
}
void DocumentWorkspaceWidget::considerAncestors(const QString& Path, const QString& Mode)
{
    const bool Far = RemotePath(Path);
    if (hosted_ || Mode == QLatin1String("off") || !workspaceRoot_.isEmpty() || Path.isEmpty() || (!Far && !QFileInfo(Path).isAbsolute())) return;
    if (workspace::IsInside(Path, recoveryRoot_, false)) return;
    if (PreferenceValue(appliedPreferences_, QStringLiteral("workspace/ancestorDetection")).toString() == QLatin1String("off")) return;
    // 열린 워크스페이스 창 안의 파일이면 찾지 않는다(그 창이 더 깊은 후보보다 이긴다).
    if (workspace::Registry::Instance().WindowContaining(Path)) return;
    // 기억한 선택: 파일을 품은 가장 깊은 기준 루트.
    auto Choices = AncestorChoices(appliedPreferences_);
    QString Base;
    for (auto At = Choices.cbegin(); At != Choices.cend(); ++At)
        if (At.key().size() > Base.size() && workspace::IsInside(Path, At.key(), false)) Base = At.key();
    if (!Base.isEmpty()) {
        const auto Chosen = Choices.value(Base);
        if (Chosen == QLatin1String("none")) return;
        if (Far || QFileInfo(Chosen).isDir()) { openAncestor(Chosen, Path, Mode); return; }
        // 기억한 루트가 사라졌다: 그 기억은 버리고 다시 찾는다.
        Choices.remove(Base); StoreAncestorChoices(Choices); refreshPreferences();
    }
    const auto Generation = ++ancestorGeneration_;
    auto Known = workspaceStore().ProfileRoots();
    if (recent_) for (const auto& Entry : recent_->Entries()) if (Entry.kind_ == QLatin1String("folder")) Known.append(Entry.path_);
    if (Far) {
        const auto At = std::find_if(documents_.cbegin(), documents_.cend(), [&Path](const auto& Each) { return Each->path_ == Path && Each->remote_ && Each->remote_->server_.client_; });
        const auto Folder = remote::Parent(*remote::Parse(Path));
        if (At == documents_.cend() || !Folder) return;
        const auto Doc = (*At)->remote_;
        const auto Source = std::make_shared<EndpointSource>(Doc->server_, Doc->open_ ? std::optional(Doc->open_->result_) : std::nullopt);
        // 상위 폴더 전체를 한 번에 묻는다. 물어볼 수 없으면 알려진 폴더의 경로만 비교한다.
        Source->Ancestors(this, remote::Uri(*Folder), {}, [this, Source, Generation, Path, Mode, Known, From = *Folder](std::vector<explorer::RemoteAncestor> Found, const QString&) {
            if (Generation != ancestorGeneration_) return;
            QList<workspace::Candidate> Result;
            int Level = 0;
            for (std::optional<remote::Location> Folder = From; Folder; Folder = remote::Parent(*Folder), ++Level) {
                workspace::Candidate Item; Item.root_ = remote::Uri(*Folder);
                if (Item.root_ == explorer::RemoteRootOf(Item.root_) && Item.root_.startsWith("hc://")) break;
                const auto Hit = std::find_if(Found.cbegin(), Found.cend(), [Level](const auto& Each) { return Each.up_ == Level; });
                if (Hit != Found.cend()) {
                    Item.kind_ = Hit->editor_ ? workspace::Candidate::Kind::HyperEditor : workspace::Candidate::Kind::MultiRoot;
                    if (Hit->savedMs_ > 0) Item.savedAt_ = QDateTime::fromMSecsSinceEpoch(Hit->savedMs_);
                    Item.documentCount_ = Hit->documents_;
                } else if (Known.contains(Item.root_)) Item.kind_ = workspace::Candidate::Kind::Known;
                else continue;
                Result.append(Item);
            }
            applyAncestorResult(Path, Mode, Result);
        });
        return;
    }
    auto* Watcher = new QFutureWatcher<workspace::FindResult>(this);
    connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Generation, Path, Mode] {
        const auto Result = Watcher->result(); Watcher->deleteLater();
        if (Generation == ancestorGeneration_) applyAncestorResult(Path, Mode, Result.candidates_);
    });
    Watcher->setFuture(QtConcurrent::run([Path, Known] { return workspace::FindAncestorWorkspaces(Path, Known); }));
}
void DocumentWorkspaceWidget::applyAncestorResult(const QString& Path, const QString& Mode, const QList<workspace::Candidate>& Candidates)
{
    if (!workspaceRoot_.isEmpty() || Candidates.isEmpty() || !explorer_) return;
    // 그동안 파일을 닫았으면 그만둔다.
    if (std::none_of(documents_.cbegin(), documents_.cend(), [&Path](const auto& Each) { return workspace::SamePath(Each->path_, Path); })) return;
    const bool Ask = PreferenceValue(appliedPreferences_, QStringLiteral("workspace/ancestorDetection")).toString() == QLatin1String("ask");
    if (Candidates.size() == 1 && !Ask) { openAncestor(Candidates.first().root_, Path, Mode); return; }
    // 둘 이상(또는 ‘묻기’): 탐색기 맨 위 선택 카드. 기본은 가장 최근에 저장한 후보, 없으면 가장 가까운 후보.
    ancestorPicks_.clear();
    QList<ExplorerPanel::PickChoice> Choices;
    const auto Remember = Candidates.first().root_;
    int Default = 0; QDateTime Newest;
    for (int At = 0; At < Candidates.size(); ++At) {
        const auto& Each = Candidates[At];
        if (Each.savedAt_.isValid() && (!Newest.isValid() || Each.savedAt_ > Newest)) { Newest = Each.savedAt_; Default = At; }
        ExplorerPanel::PickChoice Choice;
        Choice.root_ = Each.root_; Choice.name_ = folderName(Each.root_);
        Choice.tag_ = Each.kind_ == workspace::Candidate::Kind::MultiRoot ? tr("MRE 세션") : tr("워크스페이스");
        QStringList Detail{displayPath(Each.root_)};
        if (Each.documentCount_ >= 0) Detail.append(tr("지난 세션 문서 %1개").arg(Each.documentCount_));
        if (Each.savedAt_.isValid()) Detail.append(QLocale().toString(Each.savedAt_.toLocalTime(), QLocale::ShortFormat));
        Choice.description_ = Detail.join(QStringLiteral(" · "));
        Choices.append(Choice); ancestorPicks_.append({Each.root_, Path, Remember, false});
    }
    // 바로 위 폴더를 새 워크스페이스로(MRE 의 동작). 이미 후보면 뺀다.
    const auto Parent = RemotePath(Path) ? remote::Uri(*remote::Parent(*remote::Parse(Path))) : workspace::NormalizePath(QFileInfo(Path).absolutePath());
    if (std::none_of(Candidates.cbegin(), Candidates.cend(), [&Parent](const auto& Each) { return workspace::SamePath(Each.root_, Parent); })) {
        ExplorerPanel::PickChoice Choice; Choice.root_ = Parent; Choice.name_ = tr("바로 위 폴더를 새 워크스페이스로");
        Choice.description_ = displayPath(Parent); Choice.newWorkspace_ = true;
        Choices.append(Choice); ancestorPicks_.append({Parent, Path, Remember, true});
    }
    ExplorerPanel::PickChoice None; None.name_ = tr("워크스페이스 없이 열기"); None.description_ = tr("문서 모드로 둡니다.");
    Choices.append(None); ancestorPicks_.append({QString(), Path, Remember, false});
    Choices[Default].checked_ = true;
    explorer_->ShowPick(folderName(Path), Choices);
    // 탐색기가 닫혀 있거나 접혀 있으면 펼친다. 키보드 포커스는 옮기지 않는다.
    if (explorerTool_) { if (explorerTool_->isClosed()) explorerTool_->toggleView(true); if (explorerTool_->isAutoHidden()) explorerTool_->bringToFront(); }
}
void DocumentWorkspaceWidget::openAncestor(const QString& Root, const QString& Path, const QString& Mode)
{
    if (!workspaceRoot_.isEmpty() || workspace::IsInside(Root, recoveryRoot_, false)) return;
    if (RemotePath(Root)) { openRemoteWorkspace(Root, WorkspaceOrigin::Ancestor, Mode == QLatin1String("bind"), Path); return; }
    {
        const QScopedValueRollback Guard(bindOnly_, Mode == QLatin1String("bind"));
        if (!bindWorkspace(workspace::NormalizeRoot(Root), WorkspaceOrigin::Ancestor)) return;
    }
    ancestorOpened(Path);
}
void DocumentWorkspaceWidget::ancestorOpened(const QString& Path)
{
    for (const auto& Each : documents_) if (workspace::SamePath(Each->path_, Path)) { activate(Each); break; }
    if (!explorer_) return;
    QStringList Actions{tr("되돌리기")};
    if (pendingSession_ && !pendingSession_->documents_.isEmpty()) Actions.append(tr("모두 열기"));
    explorer_->ShowNotice(QStringLiteral("ancestorOpened"), fm::ui::Banner::Info, tr("상위 폴더의 워크스페이스 %1을(를) 열었습니다").arg(folderName(workspaceRoot_)),
        displayPath(workspaceRoot_), Actions);
}
void DocumentWorkspaceWidget::undoAncestorWorkspace()
{
    if (workspaceRoot_.isEmpty()) return;
    saveWorkspace();
    // 방금 연 파일과 원래 있던 문서는 남기고, 자동으로 되살린 문서 가운데 고치지 않은 것만 닫는다.
    for (const auto& Path : std::exchange(autoRestoredPaths_, {})) {
        const auto At = std::find_if(documents_.begin(), documents_.end(), [&Path](const auto& Each) { return workspace::SamePath(Each->path_, Path); });
        if (At != documents_.end() && !(*At)->Dirty()) closeTab(int(std::distance(documents_.begin(), At)));
    }
    RememberSetting(QStringLiteral("workspace/lastRoot"), QString());
    unbindWorkspace();
}
void DocumentWorkspaceWidget::openRemainingSessionDocuments()
{
    if (explorer_) explorer_->HideNotice();
    if (!pendingSession_) return;
    const auto State = *std::exchange(pendingSession_, std::nullopt);
    restoreWorkspaceDocuments(State, false);
}
void DocumentWorkspaceWidget::explorerRename(const QString& Path, const QString& NewName)
{
    if (!explorer_ || hosted_) return;
    // 열린 문서(그 폴더 아래 포함)는 닫았다가 새 이름으로 다시 연다. 저장하지 않은 변경이 있으면 바꾸지 않는다.
    QList<std::shared_ptr<Tab>> Affected;
    for (const auto& Each : documents_) if (!Each->closed_ && !Each->path_.isEmpty() && Each->temporarySource_.isEmpty() && workspace::IsInside(Each->path_, Path, false)) Affected.append(Each);
    for (const auto& Each : Affected) if (Each->Dirty() || Each->saving_ || Each->loading_ || Each->pane_->SqliteDirty()) {
        explorer_->FinishRename(Path, {}, tr("%1에 저장하지 않은 변경이 있습니다. 저장하거나 닫은 뒤 다시 바꾸십시오.").arg(documentName(*Each))); return;
    }
    if (RemotePath(Path)) { renameRemote(Path, NewName); return; }
    const auto Current = active();
    struct Reopen { QString path_; bool active_ = false; };
    QList<Reopen> Again;
    for (const auto& Each : Affected) {
        Again.append({Each->path_, Each == Current});
        const auto At = std::find(documents_.begin(), documents_.end(), Each);
        if (At != documents_.end()) closeTab(int(std::distance(documents_.begin(), At)));
        if (std::find(documents_.begin(), documents_.end(), Each) != documents_.end()) {
            explorer_->FinishRename(Path, {}, tr("%1을(를) 닫지 못해 이름을 바꾸지 않았습니다.").arg(documentName(*Each))); return;
        }
    }
    QString Renamed;
    const auto Result = explorer::RenameEntry(Path, NewName, &Renamed);
    const auto From = workspace::NormalizePath(Path);
    std::shared_ptr<Tab> Focus;
    for (const auto& Item : Again) {
        const auto Target = Result.ok_ ? Renamed + workspace::NormalizePath(Item.path_).mid(From.size()) : Item.path_;
        auto Opened = find(open(Target, false, {}, false)["documentId"].toString());
        if (Item.active_) Focus = Opened;
    }
    if (Focus) activate(Focus);
    explorer_->FinishRename(Path, Result.ok_ ? Renamed : QString(), Result.ok_ ? QString() : Result.error_);
    update();
}
void DocumentWorkspaceWidget::renameRemote(const QString& Path, const QString& NewName)
{
    // 이름을 바꾼 뒤에 탭을 새 위치로 옮긴다. 실패하면 열린 문서는 그대로다.
    explorer_->RenameRemote(Path, NewName, [this, Path](const QString& Renamed, const QString& Error) {
        if (!explorer_) return;
        if (!Error.isEmpty()) { explorer_->FinishRename(Path, {}, hc::ui::DescribeDocumentError(Error).Summary()); return; }
        const auto Current = active();
        std::shared_ptr<Tab> Focus;
        const auto Open = documents_;
        for (const auto& Each : Open) {
            // 기다리는 동안 고친 문서는 닫지 않는다. 예전 위치의 문서로 남아 저장할 곳을 다시 고르게 된다.
            if (Each->closed_ || !workspace::IsInside(Each->path_, Path, false) || Each->Dirty() || Each->saving_) continue;
            const auto Target = Renamed + Each->path_.mid(Path.size());
            const bool Active = Each == Current;
            closeTab(int(std::distance(documents_.begin(), std::find(documents_.begin(), documents_.end(), Each))));
            if (std::find(documents_.begin(), documents_.end(), Each) != documents_.end()) continue;
            const auto Opened = find(open(Target, false, {}, false)["documentId"].toString());
            if (Active) Focus = Opened;
        }
        if (Focus) activate(Focus);
        explorer_->FinishRename(Path, Renamed, {});
        update();
    });
}
void DocumentWorkspaceWidget::openFromExplorer(const QString& Path, bool Beside)
{
    // HyperViewer 는 지금 문서를 바꾼다. HyperEditor 는 탭으로 연다(옆에 열기는 포커스 문서 묶음의 오른쪽).
    if (hosted_) {
        const auto Reply = open(Path, true, {}, false);
        if (Reply.contains("error")) ShowShellError(Message(Reply["error"].toString()));
        return;
    }
    const auto Before = active();
    const auto Reply = open(Path, false, {}, false);
    if (Reply.contains("error")) { ShowShellError(Message(Reply["error"].toString())); return; }
    if (!Beside || !tabbed_) return;
    const auto Opened = find(Reply["documentId"].toString());
    if (Opened && Before && Opened != Before && Before->dock_ && Before->dock_->dockArea() && !Before->dock_->isAutoHidden())
        docks_->moveDockWidget(Opened->dock_, fm::dock::DropArea::Right, Before->dock_->dockArea());
}
}
