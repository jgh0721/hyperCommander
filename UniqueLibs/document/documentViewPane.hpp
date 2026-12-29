#pragma once
#include "viewUiContribution.hpp"
#include "commonLibs/document/documentFormatSupport.hpp"
#include "documentViewKind.hpp"
#include "documentStatusBar.hpp"
#include "documentStorageAdapter.hpp"
#include "commonLibs/document/documentRecovery.hpp"
#include "hwpOpenWindow.hpp"
#include "documentToolPanel.hpp"
#include "documentProgressOverlay.hpp"
#include <QPointer>
#include <QToolBar>
#include <QWidget>
#include <QJsonObject>
#include <functional>
#include <memory>
#include <optional>

class QHBoxLayout;
class QMenu;
class QTreeView;
class QTimer;
class QBaseView;
class QTextView;
class QPDFView;
class QImageView;
namespace hc::sqlite { class DocumentView; struct ProtectedKey; }
namespace hc::ui { struct ErrorScreen; }
namespace fm::ui { class ErrorPanel; }
namespace hc::document
{
    struct RemoteDocument;
    struct RemoteSphinxProject;
    class EpubProcessView;
    class VideoDocument;
    class MarkdownDocumentView;
    class RstDocumentView;
    class EpubSourceEditor;
    class ImageReadingView;
    class BookReader;
    class ImageQualityPanel;
    class ImageQualityTarget;
    class ImageUpscalerKeeper;
    class ImageExportDialog;
    class ImageExportJob;
    struct ImageAdjustment;
    struct ImageExportOptions;
    struct ImageExportSource;
    class ImageWatermarkCleaner;
    class ImageFramePlayer;
    class PeerCanvas;
    class DocumentViewPane final : public QWidget
    {
        Q_OBJECT
    public:
        explicit DocumentViewPane(QWidget* Parent = nullptr);
        ~DocumentViewPane() override;
        void ShowTextLoadingPreview(const QString& Text);
        bool HasTextLoadingPreview() const;
        void ShowLoadingPreview(const QImage& Image,bool Partial=false);
        // 열기 실패(Carbon 시안 er-10..13): 빈 문서 자리를 오류 화면(공용 오류 패널, 빈 상태 배치)으로 덮는다.
        // 다시 열기 · 다시 시도 = RetryRequested, 다른 파일 선택(파일 없음) = OpenOtherRequested. Load · 다시 읽기 시작에 숨긴다.
        fm::ui::ErrorPanel* ShowOpenError(const hc::ui::ErrorScreen& Screen);
        void HideOpenError();
        fm::ui::ErrorPanel* OpenError() const { return openError_; }
        bool IsReadOnly() const { return readOnly_; }
        ViewUiContribution Contribution() const { return contribution_; }
        bool Load(const TextInput& Input, bool Traverse, bool ImageEditing = true, const sqlite::ProtectedKey* SqliteKey = nullptr);
        void ConfigureHwp(WebProcessRuntime Runtime) { hwpRuntime_ = std::move(Runtime); }
        void SetUnlimitedBytes(bool Enabled) { unlimitedBytes_ = Enabled; }
        void ConfigureEpub(WebProcessRuntime Runtime,bool Editing=false) { epubRuntime_ = std::move(Runtime);epubConfigured_=true;epubEditingAllowed_=Editing; }
        bool CanEditEpub()const;bool CanSaveEpub()const;bool CanPrepareEpubSave()const;bool PrepareEpubSave(bool SaveAs);
        bool IsMarkdown() const { return markdown_ != nullptr; }
        bool MarkdownSourceVisible() const;
        bool IsRst() const { return rst_ != nullptr; }
        // Markdown · reStructuredText: 소스와 미리보기를 함께 가진 문서.
        bool HasPreview() const { return markdown_ != nullptr || rst_ != nullptr; }
        bool PreviewSourceVisible() const;
        // 미리보기 전체 화면( .md · .rst ): 미리보기만 남기고, 끄면 들어가기 전의 보기로 돌아간다.
        void SetPreviewOnly(bool Enabled);
        bool IsPreviewOnly() const;
        // 전체 화면의 이미지 · 만화 · 웹툰은 테마와 상관없이 어두운 바탕에 놓는다.
        void SetImageFullscreen(bool Active);
        // 빠른 보기의 도구 줄: 형식마다 자주 쓰는 것만 한 줄에 남긴다. 뺀 명령은 메뉴와 단축키에 그대로 있다.
        void TrimPreviewToolbar();
        // 빠른 보기는 도구 줄을 이 칸 밖, 도구 창 위까지 걸치는 한 줄에 둔다. 도구 줄의 주인은 그대로 이 칸이다.
        // 옮겨 둔 도구 줄은 이 칸이 바뀌거나 사라지기 전에 돌아온다.
        void ReturnToolbar();
        // 그 줄의 치수: 높이 40, 단추 24, 그림 16.
        void FitPreviewToolbar();
        // Widget 이 이 문서의 것인가. 밖에 옮겨 둔 도구 줄도 문서의 것이다.
        bool Owns(const QWidget* Widget) const;
        // 이름으로 찾는다. 밖에 옮겨 둔 도구 줄 안도 본다.
        template <class T> T* Part(const QString& Name) const
        {
            if (auto* Found = findChild<T*>(Name)) return Found;
            auto* Bar = PrimaryToolbar();
            return Bar && Bar->parentWidget() != this ? Bar->template findChild<T*>(Name) : nullptr;
        }
        // 전체 화면 이미지의 아래 줄: 크기 · 배율 · 맞춤 · 품질 · 형식. 책을 읽는 중이면 빈 글이다.
        QString ImageCaption(qint64 FileSize) const;
        // Markdown · reST 문서의 개요. 없으면 nullptr.
        QTreeView* OutlineView() const;
        // 다른 문서에서 넘어온 위치: 줄( 1부터 )로 간다. 텍스트 계열 보기에서만 뜻이 있다.
        void GoToLine(int Line);
        bool IsEpub() const { return viewId_ == "epub"; }
        bool IsProcessDocument() const { return UsesDocumentWebHelper() || IsEpub() || IsVideo(); }
        bool UsesDocumentWebHelper() const { return hc::document::IsWebDocumentFormat(viewId_); }
        // SQLite 데이터베이스 작업 창(설계 261113). 저장 · 인쇄가 없고 문서 바이트를 읽지 않는다.
        bool IsVideo() const { return viewId_ == "video"; }
        VideoDocument* Video() const { return video_; }
        bool IsSqlite() const { return viewId_ == "sqlite"; }
        // 설정 › SQLite › 글꼴을 다시 읽는다(문서 창의 설정 반영).
        void ReloadSqlitePreferences();
        // 단축키 범위 sqlite · sqlite.query · sqlite.grid · sqlite.schema 가 Focus 에서 켜지는가.
        bool OwnsSqliteScope(const QString& Scope, QWidget* Focus) const;
        // 다시 읽기(Ctrl+R): SQLite 는 문서를 다시 열지 않고 스키마 · 열린 표를 다시 읽는다.
        bool RefreshSqlite();
        // 커밋하지 않은 표 편집 · 열린 트랜잭션(설계 6.2 · 6.3). 저장(Ctrl+S)은 커밋, 탐색기 이름 바꾸기는 막는다(설계 4.6).
        bool SqliteDirty() const;
        bool CommitSqlite();
        bool RequestClose();
        void SetReadingSource(const QString& Path, const QString& Entry, bool ArchiveFolder = false);
        QByteArray Content() const;
        QString SearchText() const;
        // False for documents whose copy would not fit in memory comfortably.
        bool FitsSearchPanel() const;
        std::function<QJsonArray()> CaptureBookSearchSources(const QString& Document) const;
        bool ApplySearchText(const QString& Expected, const QString& Replacement);
        void SelectSearchRange(qint64 Start, qint64 Length);
        // Session bytes and, for text, why they cannot be written in the document's
        // encoding. Both come from one serialization so a save never pairs bytes
        // with another revision's verdict.
        struct SessionSerialization { QByteArray bytes_; std::optional<storage::Error> error_; };
        SessionSerialization SerializeSession() const;
        TextSnapshot CaptureTextSnapshot() const;
        QByteArray SessionContent() const;
        std::optional<TextRecoveryState> CaptureTextRecovery(QByteArray& Bytes, bool IncludeText = true) const;
        // Loaded holds the text of a record with native_, filled by the reading thread.
        bool RestoreTextRecovery(const RecoverySnapshot& Record, const std::shared_ptr<hc::text::TextDocumentLoader>& Loaded = {}, qsizetype Utf16Count = -1);
        void RestoreTextPosition(const TextRecoveryState& State);
        // Read-only for as long as this view shows the document.
        void LockText();
        void AttachRemote(std::shared_ptr<RemoteDocument> Document, bool Viewer, const TextInput& Input);
        storage::Result<QByteArray> Export(const QString& Destination,bool SaveEpubOriginal=false) const;
        DocumentEncoder CaptureSave(const QString& Destination, bool SaveEpubOriginal = false, std::optional<QByteArray> Content = std::nullopt,
            std::optional<storage::Error> ContentError = std::nullopt) const;
        void CommitSaved(const QString& Path, const QByteArray& Bytes, const QByteArray& Content, const QByteArray& Hash, bool Current);
        void ReportSaveFailure(const QByteArray& Content, const QString& Error);
        QJsonObject Execute(const QJsonObject& Request);
        QString ViewId() const { return viewId_; }
        bool IsBusy() const;
        bool HasLoadingPreview() const;
        bool ImagePresentationReady() const;
        bool IsEditing() const;
        bool IsEpubEditing() const;
        DocumentViewKind Kind() const;
        void DiscardEpubRecovery();
        void SetEpubRecoveryEnabled(bool Enabled);
        void CheckpointEpub();
        // HotExit (D9): the EPUB draft path, whether it holds the current edits, and the editor workspace flush.
        QString EpubDraftPath() const;
        // D11: page, zoom mode/level and the in-page scroll of a PDF (empty for other views).
        QJsonObject PdfPosition() const;
        // D11: moves the EPUB reader to a recorded locator once its reading state is ready.
        void LocateEpub(const QString& Locator);
        bool EpubDraftCurrent() const;
        bool EpubDraftEnabled() const;
        void FlushEpubWorkspace();
        bool CanUndo() const;
        bool CanRedo() const;
        void Undo();
        void Redo();
        void Commit(const QString& Path = {}, const QByteArray& Bytes = {});
        void Cancel();
        void Focus();
        // Moves the Win32 keyboard focus from an out-of-process view in this pane (EPUB reader, HWP,
        // previews) to this pane's window. Call before the pane is hidden; true when the focus was moved.
        bool ReleaseNativeFocus();
        void SetReadOnly(bool Enabled);
        void SetClipboardBroker(bool Enabled);
        QJsonObject ViewState() const;
        bool HasBook() const { return bookReader_ != nullptr; }
        void SetBookFullscreen(bool On);
        QList<DocumentStatusField> StatusFields() const;
        void RunStatusCommand(const QString& Id);
        QJsonObject CaptureSelection() const;
        void ApplyClipboard(const QString& Mode,const QString& Text,const QJsonObject& Selection);
        QWidget* InputWidget() const;
        QBaseView* View() const { return view_; }
        // The view's own toolbar row (text, PDF, image, Markdown, EPUB); nullptr for HWP.
        QToolBar* PrimaryToolbar() const;
        EpubSourceEditor* EpubEditor() const { return epubEditor_; }
        // 도킹 작업 공간이 가져갈 칸(개요 · 책 구조 · 문제 · 출력). 화면 · EPUB 편집기가 생긴 뒤 새로 생긴 칸만 돌려준다.
        QList<DocumentToolPanelItem> TakeToolPanels();
        // 옆에 미리보기 열기(Markdown · reST): 미리보기 칸을 넘기고 되돌린다.
        bool CanTakePreview() const;
        QWidget* TakePreview();
        void ReturnPreview();
        bool IsPreviewTaken() const;
        // Image, PDF and EPUB editing commands dispatched by the workspace shortcut router.
        bool RunViewCommand(const QString& Id);
        bool CanRunViewCommand(const QString& Id) const;
        // False unless this is a reST document.
        bool BuildRemoteProject(const RemoteSphinxProject& Project);
        void SetShortcutBindings(const QJsonObject& Bindings);
        // Status-bar picker for a field ("encoding", "eol", "page", …) anchored at its button.
        void OpenStatusPicker(const QString& Id, QWidget* Anchor);
        // "변환하여 저장": checked before anything changes; ErrorCode receives the reason on failure.
        bool SetSaveEncoding(const QString& Encoding, bool Bom, QString* ErrorCode = nullptr);
        QString SaveEncoding() const { return encoding_; }
        bool SaveBom() const { return bom_; }
    signals:
        // From the notice above a text shown in part.
        void WholeDocumentRequested();
        void LongLineEditingRequested();
        // 넘긴 칸을 보여 달라("outline" · "bookTree" · "problems" · "output").
        void ToolPanelRequested(const QString& Kind);
        // "다시 읽기 (해석만)": the workspace re-decodes the loaded bytes.
        void ReinterpretRequested(const QString& Encoding);
        // A command such as Ctrl+G asks the workspace to open the picker of a status field.
        void StatusPickerRequested(const QString& Id);
        void ContentChanged();
        void SearchRequested(const QString& Query);
        void ViewStateChanged();
        void TextMetricsChanged();
        void OpenRequested(const QString& Path);
        void ArchiveImageStepRequested(int Direction);
        void ImageExportProgressed(const hc::document::DocumentProgress& Progress);
        void ImageExportFinished(const QString& Token, const hc::document::DocumentProgressResult& Result);
        // 다른 파일을 열고 그 줄로 간다( reST 개요 · 진단 · 참조 · 미리보기 클릭 ).
        void OpenAtRequested(const QString& Path, int Line);
        // 미리보기 전체 화면을 켜고 끈다( .md · .rst ).
        void PreviewFullScreenRequested();
        // 창의 명령을 id 로 부른다( 새 Sphinx 프로젝트 · reST 설정 ).
        void WorkspaceCommandRequested(const QString& Id);
        // A window shortcut (DocumentShortcutRegistry "common" scope) pressed in the EPUB reader process.
        void HostCommandRequested(const QString& Id);
        void SaveRequested();
        void EpubSaveRequested(bool SaveAs);
        void EncodingRequested(const QString& Encoding);
        void ClipboardRequested(const QString& Mode);
        void EditImageRequested(const QImage& Image);
        void ReadingSelected();
        void ReadingVolumeChanged(const QString& Path);
        void EscapeRequested();
        void FullscreenRequested();
        void RetryRequested();
        void OpenOtherRequested();
        void EditEpubRequested();
    protected:
        void resizeEvent(QResizeEvent* Event) override;
        void showEvent(QShowEvent* Event) override;
        bool eventFilter(QObject* Watched, QEvent* Event) override;
    private:
        friend class BookReader;
        BookReader* bookReader_ = nullptr;
        QWidget* loadingPreview_ = nullptr;
        QWidget* textLoadingPreview_ = nullptr;
        fm::ui::ErrorPanel* openError_ = nullptr;
        std::optional<TextRecoveryState> pendingTextScroll_;
        void restoreTextScroll();

        // A Ctrl+Q preview loads while the file panel keeps the keyboard; it may take it only after the user entered.
        bool previewKeepsPanelKeyboard() const;
        bool editEpub(const QString& Locator={},int Chapter=-1);
        // Mode menu and View/Edit menu items per view kind (documentViewMenus.cpp).
        void buildTextChrome(QMenu* Menu, bool Language);
        // A larger text is converted on a worker thread, and the menus do not count what an encoding cannot hold.
        static constexpr std::size_t DirectEncodingBytes = 32 * 1024 * 1024;
        // For the menus: goes to the first character without a code in Encoding and tells how many there are.
        void convertEncoding(const QString& Encoding);
        void setSaveFormat(const QString& Encoding, bool Bom, TextSnapshot Text);
        void buildTextViewItems(bool Zoom);
        void buildMarkdownChrome();
        // Save As within the text family: .md/.markdown wraps the editor in the Markdown view, any other
        // extension unwraps it. The same QTextView stays, so content, caret and Undo survive the switch.
        void selectTextLanguage(const QString& Name);
        void syncTextMode();
        void attachMarkdown(const QString& Path);
        void detachMarkdown();
        // .rst/.rest: the same wrapping as Markdown, with the reST view (outline · source · Sphinx preview · problems).
        void buildRstChrome();
        void attachRst(const QString& Path);
        void detachRst();
        void syncRstChrome();
        bool markdownEditing_ = false;
        void syncMarkdownChrome();
        void buildPdfChrome();
        void buildImageChrome();
        // Image, comic and webtoon share one pane: titles and items follow Kind() (documentViewMenus.cpp).
        void syncImageChrome();
        // 보기 품질 · AI 업스케일 · 화질 보정: 읽기 뷰와 일반 이미지 뷰 중 보이는 쪽을 다룬다(documentViewQuality.cpp).
        ImageQualityTarget* qualityTarget() const;
        void buildQualityPanel();
        bool qualityPanelShown() const;
        void showQualityPanel(bool Show);
        void restoreQualityPanel();
        bool runQualityCommand(const QString& Id);
        bool openQualityPicker(const QString& Id, QWidget* Anchor);
        QHBoxLayout* imageRow_ = nullptr;
        ImageQualityPanel* qualityPanel_ = nullptr;
        ImageUpscalerKeeper* upscalerKeeper_ = nullptr;
        // 변환해서 저장: 창 → 장면 고르기 → 작업. 작업은 다음 이미지로 넘어가도 이어지고 탭을 닫으면 멈춘다.
        void openExport();
        void pickScene();
        void startExport(const QList<ImageExportSource>& Items, const ImageExportOptions& Options, const ImageAdjustment& Adjustment, const QString& Title,
            const std::shared_ptr<ImageWatermarkCleaner>& Cleaner);
        QString exportStatus() const;
        QPointer<ImageExportDialog> exportDialog_;
        QPointer<ImageExportJob> exportJob_;
        QString exportToken_;
        bool exportDone_ = false;
        // EPUB(B) menu, view items and the reader row of the EPUB toolbar (documentViewMenus.cpp).
        void buildEpubChrome(QToolBar* Bar);
        void resetChrome();
        // The encoding the loaded bytes were decoded with ("다시 읽기" check mark); encoding_ is the save encoding.
        QString readEncoding_;
        TextDetection readDetection_ = TextDetection::Explicit;
        void refreshChrome();
        QAction* chromeAction(const QString& Text, const QString& Name, std::function<void()> Run, const QString& Key = {});
        QMenu* modeMenu_ = nullptr;
        // Owns the per-load mode menu and menu actions so a reload replaces them all.
        QObject* chromeOwner_ = nullptr;
        EpubProcessView* currentEpub()const;
        void applyTheme();
        bool readOnly_ = true;
        PeerCanvas* canvas_ = nullptr;
        QToolBar* toolbar_ = nullptr;
        QPointer<QToolBar> epubBar_;
        // 빠른 보기의 도구 줄에서 나란히 볼 때만 보이는 단추와 그 앞의 구분선.
        QList<QPointer<QAction>> splitTools_;
        void syncSplitTools();
        QBaseView* view_ = nullptr;
        QTextView* text_ = nullptr;
        mutable std::optional<TextSnapshot> textSnapshot_;
        mutable QString snapshotEncoding_;
        mutable bool snapshotBom_ = false;
        MarkdownDocumentView* markdown_ = nullptr;
        RstDocumentView* rst_ = nullptr;
        QPDFView* pdf_ = nullptr;
        QImageView* image_ = nullptr;
        ImageReadingView* reading_ = nullptr;
        ImageFramePlayer* animation_ = nullptr;
        HwpOpenWindow* hwp_ = nullptr;
        VideoDocument* video_ = nullptr;
        hc::sqlite::DocumentView* sqlite_ = nullptr;
        bool sqliteBroker_ = false;
        bool hwpFocusPending_ = false;
        WebProcessRuntime hwpRuntime_, epubRuntime_;
        bool epubConfigured_ = false;
        EpubProcessView* epub_ = nullptr;
        QWidget* epubFailure_=nullptr;
        bool epubClosing_ = false,epubEditingAllowed_=false;
        EpubSourceEditor* epubEditor_=nullptr;QByteArray epubBytes_;QString epubPath_;QJsonObject shortcutBindings_;
        void updateEpubMode();
        QByteArray epubSourceHash_;
        QString viewId_ = "text", encoding_ = "UTF-8", eol_ = "LF";
        bool bom_ = false, syncing_ = false;
        mutable QString statusEol_;
        QByteArray serializeContent(std::optional<storage::Error>* Error) const;
        bool unlimitedBytes_ = false;
        int quality_ = -1;
        // The slideshow outlives the image view: stepping to the next image reloads the view (plan 8.4).
        QTimer* slideshow_ = nullptr;
        bool slideshowStep_ = false;
    public:
        void CancelImageExport();
        // 장면을 고르는 동안에는 이미지 단축키가 뷰로 가지 않는다.
        bool PickingScene() const;
        void SetSlideshow(bool Running);
        bool SlideshowRunning() const;
    private:
        QByteArray originalImageBytes_, originalImageHash_;
        QString originalImagePath_;
        QString readingPath_,readingEntry_;
        bool archiveFolderNavigation_ = false;
        ViewUiContribution contribution_;
    };
}
