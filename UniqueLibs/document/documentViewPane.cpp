#include "stdafx.h"
#include "documentViewPane.hpp"
#include "bookReader.hpp"
#include "videoDocument.hpp"
#include "remoteViewport.hpp"
#include "peerCanvas.hpp"
#include <fmstyle/Glyphs.h>
#include <fmwidgets/ConnectionChip.h>
#include "startupTrace.hpp"
#include <QPlainTextEdit>
#include <QTextBlock>
#include "UniqueLibs/document/imagePerformance.hpp"
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include <QDir>
#include "UniqueLibs/qtMessageDialog.hpp"
#include "UniqueLibs/errorPanelView.hpp"
#include "epubProcessView.hpp"
#include "documentFocusRestore.hpp"
#include "markdownDocumentView.hpp"
#include "rstDocumentView.hpp"
#include "documentShortcutRegistry.hpp"
#include "epubSourceEditor.hpp"
#include "commonLibs/document/documentHostProtocol.hpp"
#include "documentThemeAdapter.hpp"
#include "imageReadingView.hpp"
#include "imageReadingNavigator.hpp"
#include "imageExportDialog.hpp"
#include "imageQualityPanel.hpp"
#include "imageFramePlayer.hpp"
#include "documentTextCodec.hpp"
#include "textContextMenu.hpp"
#include "epubReaderMenus.hpp"
#include <QMenu>
#include <QLineEdit>
#include "text/QTextView.h"
#include "text/TextLexerRegistry.h"
#include "text/ScintillaQtDirectBackend.h"
#include <Scintilla.h>
#include <QJsonArray>
#include <algorithm>
#include <array>
#include "pdf/QPDFView.h"
#include <QPointer>
#include <QScrollArea>
#include <QScrollBar>
#include "image/QImageView.h"
#include "core/ThemeManager.h"
#include "core/AppSettings.h"
#include "UniqueLibs/document/sqlite/sqliteDocumentView.hpp"
#include "UniqueLibs/bundledFonts.hpp"
#include "core/ToolbarIcons.h"
#include "core/PrintManager.h"
#include <fmstyle/ThemeManager.h>
#include <fmstyle/StyleProps.h>
#include <fmwidgets/SegmentedControl.h>
#include <QToolButton>
#include <QApplication>
#include <QKeyEvent>
#include <QEvent>
#include <QIconEngine>
#include <QPainter>
#include <QResizeEvent>
#include <QPushButton>
#include <QLabel>
#include <QClipboard>
#include <QJsonDocument>
#include <memory>
#include <QToolBar>
#include <QVBoxLayout>
#include <QComboBox>
#include <QSpinBox>
#include <QInputDialog>
#include <QSignalBlocker>
#include <QScopedValueRollback>
#include <QFileInfo>
#include <QLocale>
#include <QMessageBox>
#include <QMenu>
#include <QToolButton>
#include <QFontDatabase>
#include <QBuffer>
#include "../../commonLibs/Qt/sha256.hpp"
#include <QTemporaryFile>
#include <QPrinter>
#include <QTimer>
#include <QFile>
#include <QStandardPaths>
#include <qt_windows.h>
#include <Scintilla.h>
void InitializePortedViewResources();
namespace hc::document
{
    namespace {
        class LoadingImagePreview final : public QWidget {
        public:
            explicit LoadingImagePreview(QWidget* Parent):QWidget(Parent){setObjectName("documentLoadingPreview");}
            QImage image_;bool partial_=false;
        protected:
            void paintEvent(QPaintEvent*) override {
                QPainter Painter(this);Painter.fillRect(rect(),palette().brush(QPalette::Base));
                const auto Size=image_.size().scaled(width(),qMax(1,height()-44),Qt::KeepAspectRatio);
                Painter.drawImage(QRect(QPoint((width()-Size.width())/2,44+(height()-44-Size.height())/2),Size),image_);
                Painter.setPen(palette().color(QPalette::Text));
                Painter.drawText(QRect(8,0,qMax(1,width()-16),44),Qt::AlignCenter|Qt::TextWordWrap,partial_?tr("파일이 불완전하여 읽을 수 있는 부분의 축소 미리보기만 표시합니다. 원본 편집·저장은 사용할 수 없습니다."):tr("파일을 읽는 중입니다. 임시 미리보기이며 편집·저장은 완료 후 가능합니다."));
            }
        };
    }
    class LoadingTextPreview final : public QPlainTextEdit
    {
    public:
        using QPlainTextEdit::QPlainTextEdit;
    protected:
        void paintEvent(QPaintEvent* Event) override {
            QPlainTextEdit::paintEvent(Event);
            if (!painted_ && ImageTraceSpan::Enabled()) {
                painted_ = true;
                ImageTraceSpan Painted("text.prefix-first-paint", parentWidget()->property("hc.previewPath").toString());
            }
        }
    private:
        bool painted_ = false;
    };
    void DocumentViewPane::ShowTextLoadingPreview(const QString& Text)
    {
        if (Text.isEmpty()) { if (textLoadingPreview_) textLoadingPreview_->hide(); return; }
        if (!textLoadingPreview_) {
            auto* Preview = new LoadingTextPreview(this); Preview->setReadOnly(true);
            Preview->setLineWrapMode(QPlainTextEdit::NoWrap); Preview->setFocusPolicy(Qt::NoFocus);
            Preview->setObjectName("quickPreviewTextPrefix"); textLoadingPreview_ = Preview;
        }
        auto* Preview = static_cast<QPlainTextEdit*>(textLoadingPreview_);
        if (Preview->toPlainText() != Text) Preview->setPlainText(Text);
        Preview->setGeometry(rect()); Preview->show(); Preview->raise();
    }
    bool DocumentViewPane::HasTextLoadingPreview() const { return textLoadingPreview_ && !textLoadingPreview_->isHidden(); }
    void DocumentViewPane::ShowLoadingPreview(const QImage& Image,bool Partial){
        if (Image.isNull()) {
            if (loadingPreview_) {
                loadingPreview_->hide();
                static_cast<LoadingImagePreview*>(loadingPreview_)->image_ = {};
            }
            ShowTextLoadingPreview({});
            return;
        }
        if(!loadingPreview_)loadingPreview_=new LoadingImagePreview(this);
        auto* Preview=static_cast<LoadingImagePreview*>(loadingPreview_);
        if(!Preview->isHidden() && Preview->image_.cacheKey()==Image.cacheKey() && Preview->partial_==Partial)return;
        Preview->image_=Image;Preview->partial_=Partial;Preview->setProperty("partialImage",Partial);
        loadingPreview_->setGeometry(rect());loadingPreview_->show();loadingPreview_->raise();loadingPreview_->update();
    }
    // 창 밖에 있던 뷰가 창에 들어오면 그 창에서 열어 둔 화질 패널을 따른다.
    void DocumentViewPane::showEvent(QShowEvent* Event){QWidget::showEvent(Event);restoreQualityPanel();}
    void DocumentViewPane::resizeEvent(QResizeEvent* Event){QWidget::resizeEvent(Event);if(bookReader_)bookReader_->Arrange();if(loadingPreview_)loadingPreview_->setGeometry(rect());if(textLoadingPreview_)textLoadingPreview_->setGeometry(rect());if(openError_)openError_->setGeometry(rect());}
    fm::ui::ErrorPanel* DocumentViewPane::ShowOpenError(const hc::ui::ErrorScreen& Screen)
    {
        if(!openError_){
            // 문서 자리 빈 상태(시안 er-10 .col.g16 padding 32): 구분선 없이 종이 바탕, 사방 32.
            openError_=new fm::ui::ErrorPanel(fm::ui::ErrorPanel::Page,this);openError_->setObjectName("documentOpenError");
            openError_->setEdgeLines({});openError_->setPagePadding(QMargins(32,32,32,32));
            connect(openError_,&fm::ui::ErrorPanel::actionTriggered,this,[this](const QString& Id){
                if(Id==QLatin1String("open"))emit OpenOtherRequested();else emit RetryRequested();
            });
        }
        hc::ui::ApplyErrorScreen(openError_,Screen);openError_->setDetailsExpanded(false);
        openError_->clearActions();
        // 다음 행동은 이미 있는 동작만: 파일이 없으면 다른 파일 열기(열기…)가 주, 다시 시도. 그 밖에는 다시 열기(다시 읽기).
        if(Screen.kind_==hc::ui::ErrorKind::NotFound){
            openError_->addAction("open",tr("다른 파일 선택…"),fm::ui::ErrorPanel::Primary)->setObjectName("documentOpenOther");
            openError_->addAction("reload",tr("다시 시도"),fm::ui::ErrorPanel::Ghost)->setObjectName("documentOpenRetry");
        }else openError_->addAction("reload",tr("다시 열기"),fm::ui::ErrorPanel::Secondary)->setObjectName("documentOpenRetry");
        openError_->setGeometry(rect());openError_->show();openError_->raise();
        return openError_;
    }
    void DocumentViewPane::HideOpenError(){if(openError_)openError_->hide();}
    DocumentViewPane::DocumentViewPane(QWidget* Parent):QWidget(Parent)
    {
        InitializePortedViewResources();setObjectName("documentViewPane");
        auto* Layout=new QVBoxLayout(this);Layout->setContentsMargins(0,0,0,0);Layout->setSpacing(0);
        auto& Theme=fm::style::ThemeManager::instance();
        connect(&Theme,&fm::style::ThemeManager::changed,this,&DocumentViewPane::applyTheme);
        connect(&Theme,&fm::style::ThemeManager::fontsChanged,this,&DocumentViewPane::applyTheme);
    }
    void DocumentViewPane::SetReadingSource(const QString& Path, const QString& Entry, bool ArchiveFolder){
        readingPath_=Path;readingEntry_=Entry;
        archiveFolderNavigation_ = ArchiveFolder;
        if(markdown_)markdown_->SetResourceSource(Path,Entry);
        // F3 binds the source again after the first frame. A selected file
        // already belongs to the open chapter, whose path is its directory.
        if (reading_ && !reading_->isHidden() && !ArchiveFolder && Entry.isEmpty() &&
            QDir::fromNativeSeparators(Path).compare(originalImagePath_, Qt::CaseInsensitive) == 0)
            return;
        if (image_) {
            image_->SetArchiveFolderNavigation(ArchiveFolder);
            if (!ArchiveFolder && Entry.isEmpty()) image_->SetNavigationSource(Path);
        }
        if(reading_&&!reading_->isHidden()&&reading_->State()["pageCount"].toInt()>0&&!Path.isEmpty()&&reading_->State()["book"].toString()!=Path)
            reading_->OpenPath(Path,Entry);
    }
    bool DocumentViewPane::Load(const TextInput& Input,bool Traverse,bool ImageEditing,const sqlite::ProtectedKey* SqliteKey)
    {
        delete std::exchange(bookReader_, nullptr);
        textSnapshot_.reset();
        pendingTextScroll_.reset();
        auto* Prefix = HasTextLoadingPreview() ? static_cast<QPlainTextEdit*>(textLoadingPreview_) : nullptr;
        const auto PrefixCursor = Prefix ? Prefix->textCursor() : QTextCursor{};
        const int PrefixLine = Prefix ? Prefix->cursorForPosition(QPoint(0, 0)).blockNumber() : 0;
        const auto PrefixText = Prefix ? Prefix->toPlainText() : QString{};
        const int PrefixCaret = Prefix ? PrefixText.left(PrefixCursor.position()).toUtf8().size() : 0;
        const int PrefixAnchor = Prefix ? PrefixText.left(PrefixCursor.anchor()).toUtf8().size() : 0;
        ShowLoadingPreview({});
        ImageTraceSpan LoadTrace("document.attach-view",Input.path_);
        QString RetryLocator;
        if(epubEditor_ && !epubEditor_->IsModified() && Input.hash_==hc::crypto::Sha256::Hash(epubBytes_))RetryLocator=currentEpub()->ViewState()["locator"].toString();
        else if(epub_ && epubSourceHash_==Input.hash_) {
            const auto Last=epub_->ViewState()["lastReaderState"].toObject();
            if(!Last["profile"].toObject()["privateReading"].toBool() && Last["profile"].toObject()["resume"].toBool(hc::defaults::edit::EpubReading()["resume"].toBool()))RetryLocator=Last["locator"].toString();
        }
        const QSignalBlocker Block(this);
        // A hosted volume step keeps the reader, its shortcuts and the fullscreen navigator alive.
        if (Input.book_ && archiveFolderNavigation_ && reading_ && !reading_->isHidden() && originalImagePath_ != Input.path_) {
            originalImagePath_ = Input.path_;
            originalImageHash_ = Input.hash_;
            reading_->LoadVolume(Input.book_);
            return true;
        }
        resetChrome();
        viewId_=Input.viewId_;encoding_=Input.encoding_;bom_=Input.bom_;eol_=Input.eol_;statusEol_=Input.eol_;readEncoding_=Input.encoding_;readDetection_=Input.detection_;
        originalImageBytes_ = viewId_ == "image" ? Input.bytes_ : QByteArray{};
        originalImageHash_ = viewId_ == "image" ? Input.hash_ : QByteArray{};
        originalImagePath_ = viewId_ == "image" ? Input.path_ : QString{};
        ReturnToolbar();
        delete epubBar_.data();
        if(epubEditor_){delete epubEditor_;epubEditor_=nullptr;}
        if(auto* EditBar=findChild<QToolBar*>("imageEditToolbar"))delete EditBar;
        if(animation_){delete animation_;animation_=nullptr;}
        if(upscalerKeeper_)upscalerKeeper_->Hold();
        delete exportDialog_;
        if(qualityPanel_){delete qualityPanel_;qualityPanel_=nullptr;}
        if(reading_){delete reading_;reading_=nullptr;}
        if(markdown_){delete markdown_;markdown_=nullptr;view_=nullptr;text_=nullptr;}
        if(rst_){delete rst_;rst_=nullptr;view_=nullptr;text_=nullptr;}
        if (canvas_) { delete canvas_; canvas_ = nullptr; }
        if(view_) {delete view_;view_=nullptr;text_=nullptr;pdf_=nullptr;image_=nullptr;}
        if(imageRow_){delete imageRow_;imageRow_=nullptr;}
        if(toolbar_) {delete toolbar_;toolbar_=nullptr;}
        if(hwp_){delete hwp_;hwp_=nullptr;}
        if(video_){delete video_;video_=nullptr;}
        if(sqlite_){delete sqlite_;sqlite_=nullptr;}
        if(epub_){delete epub_;epub_=nullptr;}
        if(epubFailure_){delete epubFailure_;epubFailure_=nullptr;}
        HideOpenError();
        epubClosing_=false;
        if(IsEpub()) {
            epubSourceHash_=Input.hash_;epubBytes_=Input.bytes_;epubPath_=Input.path_;
            {
                auto* Bar=new QToolBar(tr("EPUB"),this);epubBar_=Bar;Bar->setObjectName("epubEditToolbar");Bar->setAccessibleName(tr("EPUB 도구모음"));Bar->setToolButtonStyle(Qt::ToolButtonTextOnly);layout()->addWidget(Bar);
                auto* Edit=new QAction(tr("편집"),Bar);Edit->setObjectName("epubEdit");Edit->setCheckable(epubEditingAllowed_);Edit->setToolTip(epubEditingAllowed_?tr("읽기 전용 리더와 EPUB 편집 모드 전환"):tr("HyperEditor에서 EPUB 편집"));
                if(epubEditingAllowed_) {
                    // 읽기 | 편집 segment; 편집 stays the toggle that the workspace drives.
                    auto* Read=new QAction(tr("읽기"),Bar);Read->setObjectName("epubRead");Read->setCheckable(true);Read->setChecked(true);
                    fm::ui::addToolBarSegments(Bar,{Read,Edit});  // 붙은 세그먼트(시안 .seg) — 그림 없는 동작이라 글자만
                    connect(Edit,&QAction::toggled,this,[this,Edit](bool Checked){
                        if(Checked && !editEpub()){const QSignalBlocker Block(Edit);Edit->setChecked(false);updateEpubMode();return;}
                        // Keep the draft preview surface visible while its first frame is prepared.
                        // Hiding it here prevents native attachment and leaves the original book on screen.
                        if(epubEditor_){epubEditor_->SetSourceVisible(Checked);epubEditor_->show();epub_->hide();}else epub_->show();updateEpubMode();emit ViewStateChanged();
                    });
                    connect(Read,&QAction::triggered,this,[Read,Edit]{Read->setChecked(true);if(Edit->isChecked())Edit->setChecked(false);});
                    auto* Reopen=new QAction(tr("저장본 다시 열기"),Bar);Reopen->setObjectName("epubReopen");connect(Reopen,&QAction::triggered,this,[this]{if(epubEditor_ && !epubEditor_->Snapshot()["validating"].toBool())emit OpenRequested(epubPath_);});
                }else {Bar->addAction(Edit);Edit->setEnabled(false);connect(Edit,&QAction::triggered,this,&DocumentViewPane::EditEpubRequested);}
            }
            // Readers, previews and their Chromium children are not counted or capped; the Job only ends them with their owner.
            if (!epubConfigured_) { epubRuntime_ = MakeProductEpubRuntime(QCoreApplication::applicationDirPath()); epubConfigured_ = true; }
            epub_=new EpubProcessView(epubRuntime_, {0, 0, 20000}, this);
            layout()->addWidget(epub_);epub_->show();
            epubFailure_=new QWidget(this);epubFailure_->setObjectName("epubFailure");epubFailure_->setAccessibleName(tr("EPUB 읽기 오류"));
            auto* FailureLayout=new QVBoxLayout(epubFailure_);auto* FailureText=new QLabel(epubFailure_);FailureText->setTextFormat(Qt::PlainText);FailureText->setWordWrap(true);FailureLayout->addWidget(FailureText);
            auto* Retry=new QPushButton(tr("다시 열기"),epubFailure_);Retry->setObjectName("epubRetry");FailureLayout->addWidget(Retry);
            auto* Details=new QPlainTextEdit(epubFailure_);Details->setObjectName("epubFailureDetails");Details->setAccessibleName(tr("EPUB 오류 진단 정보"));Details->setReadOnly(true);FailureLayout->addWidget(Details);
            auto* Copy=new QPushButton(tr("진단 정보 복사"),epubFailure_);FailureLayout->addWidget(Copy);
            connect(Copy,&QPushButton::clicked,this,[Details]{QApplication::clipboard()->setText(Details->toPlainText());});
            connect(Retry,&QPushButton::clicked,this,&DocumentViewPane::RetryRequested);
            layout()->addWidget(epubFailure_);epubFailure_->hide();
            connect(epub_,&EpubProcessView::Failed,this,[this,FailureText,Details,Retry](const QString& Error){
                if(epubEditor_ && epubEditor_->isVisible())return;
                const auto State=epub_->ViewState(),Last=State["lastReaderState"].toObject();
                const QJsonObject Diagnostics{{"code",Error},{"nativeError",State["nativeError"]},{"childExitCode",State["childExitCode"]},{"metrics",State["metrics"]},{"stage",Last["stage"]},{"frameCount",Last["frameCount"]}};
                FailureText->setText(tr("EPUB 본문을 표시하지 못했습니다.\n오류: %1\n다시 열면 저장된 읽기 위치를 복원합니다. 원본 파일은 변경되지 않았습니다.").arg(Error.left(1024)));
                Details->setPlainText(QString::fromUtf8(QJsonDocument(Diagnostics).toJson()));epub_->hide();epubFailure_->show();Retry->setFocus(Qt::OtherFocusReason);emit ViewStateChanged();
            });
            if(!RetryLocator.isEmpty()) {
                auto* Restore=new QTimer(epub_);Restore->setInterval(150);auto Attempts=std::make_shared<int>(0);
                connect(Restore,&QTimer::timeout,epub_,[this,Restore,Attempts,RetryLocator]{
                    const auto State=epub_->ViewState();if(++*Attempts>400 || State["status"]=="error"){Restore->deleteLater();return;}
                    if(bookReader_ || State["readingProfile"].toObject()["privateReading"].toBool() || !State["readingProfile"].toObject()["resume"].toBool(hc::defaults::edit::EpubReading()["resume"].toBool())){Restore->deleteLater();return;}
                    if(State["status"]=="ready" && State["readingStateLoaded"].toBool() && !State["readingStateRestoring"].toBool() && epub_->ReaderAction("locate",RetryLocator))Restore->deleteLater();
                });Restore->start();
            }
            contribution_={};contribution_.viewId_="epub";contribution_.menuTitle_=tr("EPUB(&B)");
            buildEpubChrome(epubBar_);
            connect(epub_,&EpubProcessView::EscapeRequested,this,&DocumentViewPane::EscapeRequested);
            connect(epub_,&EpubProcessView::FullscreenRequested,this,&DocumentViewPane::FullscreenRequested);
            // Queued: the command may close this tab, and the view emits from its polling slot.
            connect(epub_,&EpubProcessView::HostCommandRequested,this,&DocumentViewPane::HostCommandRequested,Qt::QueuedConnection);
            connect(epub_,&EpubProcessView::ViewStateChanged,this,&DocumentViewPane::ViewStateChanged);
            connect(epub_,&EpubProcessView::Loaded,this,[this]{if(auto* Edit=Part<QAction>("epubEdit"))Edit->setEnabled(true);if(isVisible() && !IsEpubEditing() && !previewKeepsPanelKeyboard())epub_->FocusInput();epub_->ReaderAction("context-menu",true);});
            // Reader right-click (plan 8.6): queued so the menu does not open inside the view's polling slot.
            connect(epub_,&EpubProcessView::ContextMenuRequested,this,[this](const QJsonObject& Request){
                if(!epub_ || IsEpubEditing() || !epub_->isVisible())return;
                std::function<void(const QString&,int)> EditAt;
                if(epubEditingAllowed_)EditAt=[this](const QString& Locator,int Chapter){Execute({{"action","epub.edit.begin"},{"locator",Locator},{"chapter",Chapter}});};
                ShowEpubReaderContextMenu(epub_,this,Request,EditAt);
            },Qt::QueuedConnection);
            return epub_->Load(Input.bytes_, 1, {}, true, false, Input.hash_);
        }
        if(UsesDocumentWebHelper()) {
            hwpFocusPending_=true;
#ifdef HC_TEST_DOCUMENT_CACHE
            const auto Cache = QDir::tempPath() + "/hc-test-viewer/rhwp";
#else
            const auto Cache = hc::defaults::edit::HwpCacheDirectory();
#endif
            hwp_=new HwpOpenWindow(Input.path_,Cache,hwpRuntime_,{},false,true,{},this);
            if (property("hc.compactPreview").toBool() && IsOfficeDocumentFormat(viewId_))
                hwp_->setProperty("hc.compactPreview", true);
            hwp_->setAttribute(Qt::WA_QuitOnClose,false);
            // The workspace owns the print command and its shortcut.
            if(auto* Print=hwp_->findChild<QAction*>("rhwp.nativePrint")){Print->setShortcut({});hwp_->removeAction(Print);}
            hwp_->setContextMenuPolicy(Qt::NoContextMenu);
            layout()->addWidget(hwp_);hwp_->show();
            contribution_={};contribution_.viewId_=viewId_;contribution_.menuTitle_=IsOfficeDocumentFormat(viewId_) ? tr("Office 문서") : tr("한글 문서");
            connect(hwp_,&HwpOpenWindow::StateChanged,this,[this]{
                emit ViewStateChanged();
                if(hwpFocusPending_ && hwp_->Document() && hwp_->Document()->Snapshot().lifecycle_==DocumentLifecycle::Ready){
                    hwpFocusPending_=false;if(isVisible())Focus();
                }
            });
            connect(hwp_,&HwpOpenWindow::Closed,this,&DocumentViewPane::ViewStateChanged);
            QTimer::singleShot(0,hwp_,&HwpOpenWindow::Open);
            return true;
        }
        if (IsVideo()) {
            readOnly_ = true;
            video_ = new VideoDocument(Input.path_, Input.video_, this);
            layout()->addWidget(video_);
            contribution_ = video_->Contribution();
            connect(video_, &VideoDocument::Changed, this, &DocumentViewPane::ViewStateChanged);
            video_->show();
            return true;
        }
        if(IsSqlite()) {
            // F4(HyperEditor)는 편집기, F3(HyperViewer)는 같은 작업 창, Ctrl+Q 빠른 보기는 열람만(설계 3 · 4.4절).
            using SqliteView=hc::sqlite::DocumentView;
            bool QuickPreview=false;
            for(auto* Owner=parentWidget();Owner;Owner=Owner->parentWidget())if(Owner->property("hc.quickPreview").toBool()){QuickPreview=true;break;}
            const auto Mode=!unlimitedBytes_?SqliteView::Mode::Editor:QuickPreview?SqliteView::Mode::QuickPreview:SqliteView::Mode::Viewer;
            sqlite_=new SqliteView(Input.path_,Mode,this);
            sqlite_->SetClipboardBrokered(sqliteBroker_);
            ReloadSqlitePreferences();
            if(!sqlite_->Actions().isEmpty()){
                toolbar_=new QToolBar(this);toolbar_->setObjectName("viewToolbar");
                toolbar_->addActions(sqlite_->Actions());layout()->addWidget(toolbar_);
            }
            layout()->addWidget(sqlite_);sqlite_->show();
            contribution_={};contribution_.viewId_=viewId_;contribution_.menuTitle_=tr("데이터베이스(&D)");contribution_.menuActions_=sqlite_->MenuActions();
            readOnly_=Mode==SqliteView::Mode::QuickPreview;
            connect(sqlite_,&SqliteView::StateChanged,this,&DocumentViewPane::ViewStateChanged);
            connect(sqlite_,&SqliteView::CopyRequested,this,[this]{emit ClipboardRequested("copy");});
            connect(sqlite_,&SqliteView::SettingsRequested,this,[this](const QString& Page){emit WorkspaceCommandRequested(Page=="sqlite-keys"?"app.settings.sqliteKeys":"app.settings.sqlite");});
            QTimer::singleShot(0,sqlite_,[View=sqlite_, Key=SqliteKey?*SqliteKey:sqlite::ProtectedKey{}]{View->Open(Key);});
            return true;
        }
        if (Input.sheet_) {
            readOnly_ = true;
            toolbar_ = new QToolBar(this);
            toolbar_->setObjectName("viewToolbar");
            layout()->addWidget(toolbar_);
            canvas_ = new PeerCanvas(this, toolbar_, *Input.sheet_, [this] { emit ViewStateChanged(); });
            layout()->addWidget(canvas_->Widget());
            canvas_->Widget()->show();
            contribution_.viewId_ = viewId_;
            contribution_.menuTitle_ = Input.sheet_->pdf_ ? tr("PDF(&P)") : tr("이미지(&I)");
            contribution_.menuActions_ = toolbar_->actions();
            return true;
        }
        bool Success=true;
        if(viewId_=="pdf") {pdf_=new QPDFView(this);view_=pdf_;Success=pdf_->LoadContent(Input.bytes_,Input.path_,Input.pdfBacking_,Input.pdfBacking_ ? Input.hash_ : QByteArray{});}
        else if(viewId_=="image") {
            image_=new QImageView(this);
            view_=image_;
            image_->SetArchiveFolderNavigation(archiveFolderNavigation_);
            connect(image_, &QImageView::ArchiveImageStepRequested, this, &DocumentViewPane::ArchiveImageStepRequested);
            image_->LoadContent(Input.image_, Input.path_, Traverse && !Input.book_ && !archiveFolderNavigation_, !ImageEditing);
            image_->SetDeferredOriginal(Input.bytes_,Input.deferredOriginalSize_);
            if (!Input.book_ && !archiveFolderNavigation_ && readingEntry_.isEmpty() && !readingPath_.isEmpty()) image_->SetNavigationSource(readingPath_);
        }
        else {
            text_ = new QTextView(this); view_ = text_;
            if (property("hc.compactPreview").toBool()) {
                text_->setProperty("hc.compactPreview", true);
                text_->setProperty("documentReadOnlySource", !property("hc.documentTab").toBool());
                // setRulerVisible은 사용자 기본 설정까지 저장하므로 이 인스턴스만 숨긴다.
                if (auto* Ruler = text_->findChild<QWidget*>("columnRuler")) Ruler->hide();
            }
            const auto Endings = Input.textSnapshot_ ? std::optional(Input.textSnapshot_->LineEndings()) : std::nullopt;
            Success = text_->LoadContent(Input.text_, Input.path_, Input.encoding_, Input.utf8_, Input.eol_, Endings, Input.utf16Count_, Input.loaded_);
            if (Success && Input.parts_) text_->SetLineParts(*Input.parts_, Input.longestLine_ <= hc::text::Scale::Current().editableLine_, *Input.textSnapshot_);
            if (Success && Input.prefixTotal_ >= 0 && (!RemotePath(Input.path_) || (property("hc.quickPreview").toBool() && !Input.path_.startsWith("hc://")))) text_->SetPrefixPreview(Input.prefixTotal_);
            connect(text_, &QTextView::WholeDocumentRequested, this, &DocumentViewPane::WholeDocumentRequested);
            connect(text_, &QTextView::LongLineEditingRequested, this, &DocumentViewPane::LongLineEditingRequested);
            // With lines shown in parts the snapshot is still the file, so searches report its positions.
            textSnapshot_ = Input.textSnapshot_;
            if (Success && textSnapshot_ && !Input.parts_)
                static_cast<ScintillaQtDirectBackend*>(text_->Backend())->AdoptTextSnapshot(*textSnapshot_);
            snapshotEncoding_ = encoding_;
            snapshotBom_ = bom_;
            readOnly_ = false;
        }
        if(!Success)return false;
        toolbar_=view_->createToolBar();
        if(!toolbar_)toolbar_=new QToolBar(this);
        toolbar_->setObjectName("viewToolbar");layout()->addWidget(toolbar_);
        connect(view_, &QBaseView::ClipboardRequested, this, &DocumentViewPane::ClipboardRequested);
        if(pdf_) {auto* Auxiliary=view_->createAuxiliaryToolBar();if(Auxiliary)layout()->addWidget(Auxiliary);}
        // A pane that is already visible would only queue the show, so commands sent at "ready" could miss the view.
        layout()->addWidget(view_);view_->show();
        contribution_.viewId_=viewId_;contribution_.menuTitle_=viewId_=="pdf"?tr("PDF(&P)"):viewId_=="image"?tr("이미지(&I)"):tr("텍스트(&X)");
        contribution_.menuActions_=toolbar_->actions();
        if(text_) {
            auto* Backend = static_cast<ScintillaQtDirectBackend*>(text_->Backend());
            connect(Backend, &ITextEditorBackend::textEdited, this, [this, Backend](qint64 Position, qint64 Removed, qint64 Inserted) {
                if (textSnapshot_) {
                    // The editor already has the new version of the same text.
                    if (auto Current = Backend->CaptureTextSnapshot(); Current.SameFormat(*textSnapshot_)) {
                        textSnapshot_ = std::move(Current);
                        return;
                    }
                    const auto Bytes = Inserted ? Backend->textRangeUtf8(Position, Position + Inserted) : QByteArray{};
                    textSnapshot_ = textSnapshot_->Replace(std::size_t(Position), std::size_t(Removed), Bytes.toStdString());
                }
            });
            connect(Backend, &ScintillaQtDirectBackend::DocumentReset, this, [this] { textSnapshot_.reset(); });
            connect(text_,&QTextView::ContentChanged,this,[this]{emit ContentChanged();});
            connect(text_, &QTextView::statusChanged, this, [this] {
                if (text_->UpdatingTextMetrics()) emit TextMetricsChanged();
                else emit ViewStateChanged();
            });
            // Encoding, line ending and indentation are status-bar pickers and 텍스트(X) submenus (no toolbar combos).
            modeMenu_=new QMenu(contribution_.menuTitle_,this);modeMenu_->setObjectName("textModeMenu");
            buildTextChrome(modeMenu_,true);buildTextViewItems(true);contribution_.menu_=modeMenu_;
            // Korean body menu shared with the EPUB source editor, instead of Scintilla's built-in English popup.
            static_cast<ScintillaQtDirectBackend*>(text_->Backend())->Send(SCI_USEPOPUP,SC_POPUP_NEVER);
            auto* Input=text_->Backend()->widget();Input->setContextMenuPolicy(Qt::CustomContextMenu);
            Input->installEventFilter(this);
            connect(Input,&QWidget::customContextMenuRequested,this,[this,Input](const QPoint& Position){
                MoveCaretForContextMenu(text_,Position);QMenu Menu(this);TextMenuOptions Options;
                if(markdown_){Options.deleteItem_=false;Options.findInSelection_=false;Options.leadingText_=tr("미리보기에서 이 위치 보기");Options.leading_=[this]{if(markdown_)markdown_->ShowSourceLineInPreview();};}
                if(rst_){Options.deleteItem_=false;Options.findInSelection_=false;Options.prepend_=[this](QMenu& Top){if(rst_)rst_->PrependSourceMenu(Top);};}
                FillTextContextMenu(Menu,text_,Options);Menu.exec(Input->mapToGlobal(Position));
            });
        }
        if(pdf_){connect(pdf_,&QPDFView::ContentChanged,this,&DocumentViewPane::ContentChanged);connect(pdf_,&QPDFView::viewStateChanged,this,&DocumentViewPane::ViewStateChanged);buildPdfChrome();}
        if(image_) {
            const auto OriginalActions=toolbar_->actions();
            if (Input.partialImage_)
                toolbar_->addWidget(new QLabel(tr("손상된 JPEG의 일부만 표시됩니다."), toolbar_));
            reading_=new ImageReadingView(this);reading_->hide();SetImageFullscreen(false);buildQualityPanel();
            // Reading context menu (plan 8.5): 쪽으로 이동… opens the page picker (a dialog in full screen), 전체 화면 toggles it.
            connect(reading_,&ImageReadingView::WorkspaceCommandRequested,this,[this](const QString& Id){if(!runQualityCommand(Id))emit WorkspaceCommandRequested(Id);});
            connect(reading_,&ImageReadingView::GoToRequested,this,[this]{emit StatusPickerRequested("page");});
            connect(reading_,&ImageReadingView::FullscreenRequested,this,&DocumentViewPane::FullscreenRequested);
            animation_=new ImageFramePlayer(this);connect(animation_,&ImageFramePlayer::Frame,image_,&QImageView::DisplayAnimationFrame);
            connect(image_,&QImageView::ContentChanged,animation_,[this]{animation_->Play(false);});
            auto* Play=toolbar_->addAction(tr("재생/정지"));Play->setObjectName("imageAnimation");Play->setShortcutContext(Qt::WidgetWithChildrenShortcut);addAction(Play);
            connect(Play,&QAction::triggered,animation_,[this]{if(!reading_->isHidden())reading_->ToggleAnimation();else animation_->Play(!animation_->Playing());});
            for(int Direction:{-1,1}){auto* Step=toolbar_->addAction(Direction<0?tr("이전 프레임"):tr("다음 프레임"));Step->setObjectName(Direction<0?"imageFramePrevious":"imageFrameNext");connect(Step,&QAction::triggered,animation_,[this,Direction]{if(!reading_->isHidden())reading_->StepAnimation(Direction);else animation_->Step(Direction);});}
            if(Input.bytes_.startsWith("GIF")||(Input.bytes_.startsWith("RIFF")&&Input.bytes_.mid(8,4)=="WEBP"))animation_->Load(Input.bytes_);
            auto* Mode=new QComboBox(toolbar_);Mode->setObjectName("imageReadingMode");Mode->setAccessibleName(tr("이미지 보기 모드"));Mode->addItems({tr("일반 이미지"),tr("코믹"),tr("웹툰")});Mode->hide();
            const auto Book = Input.book_;
            // The host may bind the provider after the first page is displayed.
            if (Book) reading_->SetVolumeNavigator([this](int Direction) {
                if (!archiveFolderNavigation_) return false;
                emit ArchiveImageStepRequested(Direction);
                return true;
            });
            const auto Path = Input.path_;
            // A fitted preview is not a full-resolution page. On session restore
            // the saved page can also differ from the file originally opened.
            const auto First = Book && Book->selectedPage_ >= 0 && !Input.partialImage_ && !Input.deferredOriginalSize_.isValid()
                ? Input.image_ : QImage{};
            connect(Mode,&QComboBox::activated,this,[this,Book,Path,First,Mode](int Value){
                if(image_->isModified()||image_->IsEditing()) {const QSignalBlocker Block(Mode);Mode->setCurrentIndex(0);hc::ui::MessageDialog::information(this,tr("읽기 모드"),tr("편집한 이미지를 저장한 후 읽기 모드로 전환하십시오."));return;}
                auto* Edit=findChild<QAction*>("imageEditMode");
                auto* EditBar=findChild<QToolBar*>("imageEditToolbar");
                auto* Fit=findChild<QComboBox*>("imageReadingFit");
                if(Value==0&&!Book&&reading_->State()["pageCount"].toInt()==0){reading_->hide();image_->show();if(Fit->count()==4)Fit->addItem(tr("늘림"));Edit->setEnabled(true);EditBar->setVisible(Edit->isChecked());return;}
                if(reading_->State()["pageCount"].toInt()==0){
                    if(Book)reading_->Load(Book,First);
                    else reading_->OpenPath(readingPath_.isEmpty()?Path:readingPath_,readingEntry_,Value);
                }
                animation_->Clear();image_->setEditTool(QImageView::None);image_->hide();EditBar->hide();Edit->setEnabled(false);reading_->show();Fit->removeItem(4);
                const bool UserSelected = !Mode->property("automaticSelection").toBool();
                reading_->SetMode(Value==2?ImageReadingView::Webtoon:Value==1?ImageReadingView::Comic:ImageReadingView::Single, UserSelected);
                // The workspace gives the active tab focus after loading. A restored background book can finish later.
                if (UserSelected) reading_->setFocus();
                emit ViewStateChanged();
            });
            connect(reading_,&ImageReadingView::VolumeChanged,this,[this](const QString& Path){readingPath_=Path;readingEntry_.clear();emit ReadingVolumeChanged(Path);});
            connect(reading_,&ImageReadingView::Changed,this,[this]{if(!reading_->isHidden())emit ReadingSelected();emit ViewStateChanged();});
            const auto ReadingOptionsStart=toolbar_->actions().size();
            auto* Rtl=toolbar_->addAction(tr("우→좌"));Rtl->setCheckable(true);Rtl->setObjectName("imageRightToLeft");connect(Rtl,&QAction::toggled,reading_,&ImageReadingView::SetRightToLeft);
            auto* Cover=toolbar_->addAction(tr("표지 단독"));Cover->setObjectName("imageCover");Cover->setCheckable(true);Cover->setChecked(AppSettings().value("imageView/comic/coverAlone").toBool());connect(Cover,&QAction::toggled,reading_,&ImageReadingView::SetCover);
            auto* Split=toolbar_->addAction(tr("펼침면 분할"));Split->setObjectName("imageSplit");Split->setCheckable(true);connect(Split,&QAction::toggled,reading_,&ImageReadingView::SetSplit);
            auto* Auto=toolbar_->addAction(tr("다음 권 자동"));Auto->setObjectName("imageAutoNext");Auto->setCheckable(true);Auto->setChecked(true);connect(Auto,&QAction::toggled,reading_,&ImageReadingView::SetAutomaticNext);
            auto* NextVolume=toolbar_->addAction(tr("다음 권"));connect(NextVolume,&QAction::triggered,reading_,[this]{reading_->OpenVolume(1);});
            auto* EditCurrent=toolbar_->addAction(tr("현재 이미지 사본 편집"));connect(EditCurrent,&QAction::triggered,reading_,[this]{const auto Image=!reading_->isHidden()?reading_->CurrentImage():image_->Content();if(!Image.isNull())emit EditImageRequested(Image);});
            auto* ReadingOptions=new QMenu(tr("읽기 설정"),toolbar_);ReadingOptions->setObjectName("imageReadingOptions");
            auto* Navigator=reading_->findChild<ImageReadingNavigator*>();
            Navigator->SetOptionsMenu(ReadingOptions);
            connect(reading_,&ImageReadingView::Changed,this,[this,Mode]{
                const QSignalBlocker ModeBlock(Mode);Mode->setCurrentIndex(reading_->State()["mode"].toInt());
                if(auto* Fit=findChild<QComboBox*>("imageReadingFit")){const QSignalBlocker FitBlock(Fit);Fit->setCurrentIndex(reading_->State()["fit"].toInt());}
            });
            for(auto* A:toolbar_->actions())if(A->objectName().startsWith("imageFrame")){toolbar_->removeAction(A);ReadingOptions->addAction(A);}
            const auto AllActions=toolbar_->actions();for(int I=int(ReadingOptionsStart)-2;I<AllActions.size();++I){toolbar_->removeAction(AllActions[I]);ReadingOptions->addAction(AllActions[I]);}
            ReadingOptions->addSeparator();
            {
                auto* Panel=ReadingOptions->addAction(tr("화질 패널 열기"));Panel->setObjectName("readingQualityPanel");
                connect(Panel,&QAction::triggered,this,[this]{runQualityCommand(QStringLiteral("image.qualityPanelOpen"));});
            }
            ReadingOptions->addMenu(reading_->WatermarkMenu(ReadingOptions));
            ReadingOptions->addSeparator();
            
            connect(image_,&QImageView::ContentChanged,this,&DocumentViewPane::ContentChanged);connect(image_,&QImageView::viewStateChanged,this,&DocumentViewPane::ViewStateChanged);
            auto* EditToolbar=new QToolBar(tr("이미지 편집"),this);EditToolbar->setObjectName("imageEditToolbar");
            auto* Edit=toolbar_->addAction(ToolbarIcons::iconByName("annotation-freetext"),tr("편집"));
            Edit->setObjectName("imageEditMode");Edit->setProperty("documentIconName","annotation-freetext");
            Edit->setToolTip(tr("이미지 편집 도구모음 표시/숨기기"));Edit->setCheckable(true);Edit->setChecked(ImageEditing);image_->SetEditModeChecked(ImageEditing);
            // Canvas context menu items the view cannot run itself (편집 모드 · 전체 화면).
            connect(image_,&QImageView::ContextCommand,this,[this,Edit](const QString& Id){if(Id==QLatin1String("image.editMode"))Edit->trigger();else if(Id==QLatin1String("image.fullscreen"))emit FullscreenRequested();else runQualityCommand(Id);});
            if(auto* Button=qobject_cast<QToolButton*>(toolbar_->widgetForAction(Edit)))Button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            connect(Edit,&QAction::toggled,this,[this,EditToolbar](bool Enabled){
                EditToolbar->setVisible(Enabled);if(Enabled)SetSlideshow(false);image_->SetEditModeChecked(Enabled);
                // A hidden drawing toolbar must not leave an active canvas tool.
                if(!Enabled)image_->setEditTool(QImageView::None);
                emit ViewStateChanged();
            });
            for(auto* Action:OriginalActions){
                const auto Name=Action->objectName();
                if(Name=="image.previous"||Name=="image.next"){
                    disconnect(Action,nullptr,image_,nullptr);const auto Direction=Name=="image.next"?1:-1;
                    connect(Action,&QAction::triggered,this,[this,Direction]{if(!reading_->isHidden())reading_->Move(Direction);else if(Direction>0)image_->nextImage();else image_->previousImage();});
                } else {toolbar_->removeAction(Action);EditToolbar->addAction(Action);}
            }
            auto* Fit=new QComboBox(toolbar_);Fit->setObjectName("imageReadingFit");Fit->addItems({tr("원본 크기"),tr("창에 맞춤"),tr("너비 맞춤"),tr("높이 맞춤"),tr("늘림")});Fit->setCurrentIndex(1);Fit->hide();
            connect(Fit,&QComboBox::activated,this,[this](int Value){if(!reading_->isHidden())reading_->SetFit(Value);else image_->setFitMode(static_cast<QImageView::FitMode>(Value));});
            auto* Gap=ReadingOptions->addAction(tr("페이지 간격"));connect(Gap,&QAction::triggered,this,[this]{bool Ok=false;const auto Value=hc::ui::InputDialog::getInt(this,tr("페이지 간격"),tr("간격 (DIP)"),reading_->State()["gap"].toInt(),0,200,1,&Ok);if(Ok)reading_->SetGap(Value);});
            auto* Bookmark=ReadingOptions->addAction(tr("책갈피 저장"));connect(Bookmark,&QAction::triggered,reading_,&ImageReadingView::Bookmark);
            auto* OpenBookmark=ReadingOptions->addAction(tr("책갈피 이동"));connect(OpenBookmark,&QAction::triggered,reading_,&ImageReadingView::OpenBookmark);
            auto* Private=ReadingOptions->addAction(tr("시크릿 읽기"));Private->setCheckable(true);connect(Private,&QAction::toggled,reading_,&ImageReadingView::SetPrivate);
            static_cast<QVBoxLayout*>(layout())->insertWidget(1,EditToolbar);
            EditToolbar->setVisible(ImageEditing);
            auto* Filters=new QComboBox(toolbar_);Filters->setObjectName("imageDisplayFilter");Filters->addItem(tr("자동"),"auto");
            for(const auto& Filter:ImageFilterRegistry::Filters())Filters->addItem(Filter.label_,Filter.id_);
            auto* Quality=new QSpinBox(this);Quality->hide();Quality->setObjectName("imageExportQuality");Quality->setRange(0,100);Quality->setValue(95);Quality->setPrefix(tr("품질 "));
            connect(Quality,&QSpinBox::valueChanged,this,[this](int Value){quality_=Value;});
            auto* Resize=EditToolbar->addAction(tr("출력 크기"));Resize->setObjectName("imageOutputSize");
            connect(Resize,&QAction::triggered,this,[this] {
                bool Accepted=false;const auto Current=image_->ContentSize();
                const int Width=hc::ui::InputDialog::getInt(this,tr("출력 크기"),tr("너비"),Current.width(),1,16384,1,&Accepted);if(!Accepted)return;
                const int Height=hc::ui::InputDialog::getInt(this,tr("출력 크기"),tr("높이"),Current.height(),1,16384,1,&Accepted);if(Accepted)image_->ApplyResize(QSize(Width,Height),image_->DisplayFilter());
            });
            Filters->hide();connect(Filters,&QComboBox::activated,image_,[this,Filters](int Index){if(auto* Target=qualityTarget())Target->SetQualityFilter(Filters->itemData(Index).toString());});
            connect(reading_,&ImageReadingView::Changed,this,[this,Mode,Rtl,Cover,Split,Auto,Filters,Fit]{
                if(!!reading_->isHidden()||!reading_->State()["pageCount"].toInt())return;const auto S=reading_->State();
                const QSignalBlocker B1(Mode),B2(Rtl),B3(Cover),B4(Split),B5(Auto),B6(Filters),B7(Fit);
                Mode->setCurrentIndex(S["mode"].toInt());Rtl->setChecked(S["rtl"].toBool());Cover->setChecked(S["cover"].toBool());Split->setChecked(S["split"].toBool());Auto->setChecked(S["automaticNext"].toBool());Filters->setCurrentIndex(Filters->findData(S["filter"].toString()));Fit->setCurrentIndex(S["fit"].toInt());
            });
            buildImageChrome();
            connect(reading_,&ImageReadingView::Changed,this,&DocumentViewPane::syncImageChrome);
            connect(image_,&QImageView::viewStateChanged,this,&DocumentViewPane::syncImageChrome);
            if (Book) {
                reading_->Load(Book, First);
                const auto State = reading_->State();
                const int Value = reading_->property("readingHistoryRestored").toBool() || State["modeOrigin"].toString() != "legacy"
                    ? State["mode"].toInt() : ImageReadingView::Comic;
                Mode->setCurrentIndex(Value);
                Mode->setProperty("automaticSelection", true);
                emit Mode->activated(Value);
                Mode->setProperty("automaticSelection", false);
                EditToolbar->hide();
                if (!readingPath_.isEmpty() && readingPath_ != Book->path_ &&
                    QDir::fromNativeSeparators(readingPath_).compare(Path, Qt::CaseInsensitive) != 0)
                    reading_->OpenPath(readingPath_, readingEntry_);
            }
            restoreQualityPanel();
        }
        connect(view_,&QBaseView::OpenRequested,this,&DocumentViewPane::OpenRequested);
        connect(view_,&QBaseView::SaveRequested,this,&DocumentViewPane::SaveRequested);
        markdownEditing_=ImageEditing;
        if(text_ && !(RemotePath(Input.path_) && Input.prefixTotal_ >= 0) && (MarkdownDocumentView::IsHtmlPath(Input.path_) || QStringList{"md","markdown"}.contains(QFileInfo(Input.path_).suffix().toLower())))attachMarkdown(Input.path_);
        else if(text_ && !(RemotePath(Input.path_) && Input.prefixTotal_ >= 0) && QStringList{"rst","rest"}.contains(QFileInfo(Input.path_).suffix().toLower()))attachRst(Input.path_);
        if (Prefix && text_ && text_->Backend()) {
            auto* Backend = text_->Backend();
            Backend->restoreViewState(PrefixCaret, PrefixLine);
            Backend->setSelectionByPos(PrefixAnchor, PrefixCaret);
        }
        if (text_ && text_->Backend() && ImageTraceSpan::Enabled())
            text_->Backend()->widget()->setProperty("hc.firstTextPaintSource", Input.path_);
        if (property("hc.compactPreview").toBool()) {
            if (pdf_) {
                pdf_->setProperty("hc.compactPreview", true);
                pdf_->setSidebarPosition(QPDFView::SidebarHidden);
                pdf_->ShowAnnotationToolBar(false);
                pdf_->setZoomMode(QPDFView::FitWidth);
            }
            if (image_) image_->setFitMode(QImageView::FitToWindow);
            if (property("hc.documentTab").toBool()) {
                if (markdown_ && !markdown_->IsHtmlReader()) markdown_->Run("markdown.split");
                if (rst_) rst_->Run("rst.split");
                if (text_) {
                    auto* Backend = static_cast<ScintillaQtDirectBackend*>(text_->Backend());
                    Backend->Send(SCI_SETEDGEMODE, EDGE_NONE);
                    Backend->Send(SCI_SETWRAPVISUALFLAGS, SC_WRAPVISUALFLAG_NONE);
                }
            } else {
                if (text_) SetReadOnly(true);
                if (HasPreview()) SetPreviewOnly(true);
            }
            for (auto* Bar : findChildren<QToolBar*>()) Bar->hide();
        }
        contribution_.menuActions_=toolbar_->actions();applyTheme();return true;
    }
    void DocumentViewPane::attachMarkdown(const QString& Path)
    {
        if(!text_ || markdown_)return;
        ReturnToolbar();
        auto* SourceBar=toolbar_;layout()->removeWidget(SourceBar);SourceBar->hide();
        layout()->removeWidget(text_);markdown_=new MarkdownDocumentView(text_,Path,markdownEditing_,this);
        text_->setProperty("documentReadOnlySource",markdown_->IsHtmlReader());
        if(markdown_->IsHtmlReader())SetReadOnly(true);
        markdown_->SetResourceSource(readingPath_,readingEntry_);
        toolbar_=markdown_->Toolbar();static_cast<QVBoxLayout*>(layout())->insertWidget(0,toolbar_);layout()->addWidget(markdown_);
        markdown_->SetSourceTools(SourceBar);markdown_->SetShortcutBindings(DocumentShortcutRegistry::Bindings(shortcutBindings_));connect(markdown_,&MarkdownDocumentView::Changed,this,&DocumentViewPane::ViewStateChanged);
        connect(markdown_,&MarkdownDocumentView::OpenRequested,this,&DocumentViewPane::OpenRequested);
        connect(markdown_,&MarkdownDocumentView::EscapeRequested,this,&DocumentViewPane::EscapeRequested);
        connect(markdown_,&MarkdownDocumentView::FullScreenToggleRequested,this,&DocumentViewPane::PreviewFullScreenRequested);
        // 마크다운(M) replaces 텍스트(X); the text submenus join it for source editing.
        delete modeMenu_;modeMenu_=nullptr;contribution_.viewActions_.clear();buildMarkdownChrome();
        connect(markdown_,&MarkdownDocumentView::Changed,this,&DocumentViewPane::syncMarkdownChrome);
        connect(markdown_,&MarkdownDocumentView::Changed,this,&DocumentViewPane::syncSplitTools);
    }
    void DocumentViewPane::detachMarkdown()
    {
        if(!text_ || !markdown_)return;
        ReturnToolbar();
        auto* Markdown=std::exchange(markdown_,nullptr);auto* MarkdownBar=toolbar_;toolbar_=nullptr;
        layout()->removeWidget(MarkdownBar);layout()->removeWidget(Markdown);
        // The hidden text bar the Markdown view took its source tools from is replaced by a fresh one.
        for(auto* Bar:findChildren<QToolBar*>("viewToolbar",Qt::FindDirectChildrenOnly))delete Bar;
        // Take the editor out of the Markdown splitter before the view goes (the same order as Load()).
        text_->setParent(this);layout()->addWidget(text_);text_->show();
        delete Markdown;delete MarkdownBar;
        toolbar_=text_->createToolBar();if(!toolbar_)toolbar_=new QToolBar(this);
        toolbar_->setObjectName("viewToolbar");static_cast<QVBoxLayout*>(layout())->insertWidget(0,toolbar_);toolbar_->show();
        resetChrome();
        contribution_.viewId_=viewId_;contribution_.menuTitle_=tr("텍스트(&X)");
        modeMenu_=new QMenu(contribution_.menuTitle_,this);modeMenu_->setObjectName("textModeMenu");
        buildTextChrome(modeMenu_,true);buildTextViewItems(true);contribution_.menu_=modeMenu_;
        contribution_.menuActions_=toolbar_->actions();applyTheme();
    }
    void DocumentViewPane::attachRst(const QString& Path)
    {
        if(!text_ || rst_ || markdown_)return;
        ReturnToolbar();
        auto* SourceBar=toolbar_;layout()->removeWidget(SourceBar);SourceBar->hide();
        layout()->removeWidget(text_);rst_=new RstDocumentView(text_,Path,markdownEditing_,this);
        toolbar_=rst_->Toolbar();static_cast<QVBoxLayout*>(layout())->insertWidget(0,toolbar_);layout()->addWidget(rst_);
        rst_->SetSourceTools(SourceBar);rst_->SetShortcutBindings(shortcutBindings_);rst_->SetReadOnly(readOnly_);
        connect(rst_,&RstDocumentView::Changed,this,&DocumentViewPane::ViewStateChanged);
        connect(rst_,&RstDocumentView::OpenRequested,this,&DocumentViewPane::OpenRequested);
        connect(rst_,&RstDocumentView::OpenAtRequested,this,&DocumentViewPane::OpenAtRequested);
        connect(rst_,&RstDocumentView::EscapeRequested,this,&DocumentViewPane::EscapeRequested);
        connect(rst_,&RstDocumentView::FullScreenToggleRequested,this,&DocumentViewPane::PreviewFullScreenRequested);
        connect(rst_,&RstDocumentView::WorkspaceCommandRequested,this,&DocumentViewPane::WorkspaceCommandRequested);
        // reST(R) replaces 텍스트(X); the text submenus join it for source editing.
        delete modeMenu_;modeMenu_=nullptr;contribution_.viewActions_.clear();contribution_.editActions_.clear();buildRstChrome();
        connect(rst_,&RstDocumentView::Changed,this,&DocumentViewPane::syncRstChrome);
        connect(rst_,&RstDocumentView::Changed,this,&DocumentViewPane::syncSplitTools);
    }
    void DocumentViewPane::detachRst()
    {
        if(!text_ || !rst_)return;
        ReturnToolbar();
        auto* Rst=std::exchange(rst_,nullptr);auto* RstBar=toolbar_;toolbar_=nullptr;
        layout()->removeWidget(RstBar);layout()->removeWidget(Rst);
        for(auto* Bar:findChildren<QToolBar*>("viewToolbar",Qt::FindDirectChildrenOnly))delete Bar;
        // Take the editor out of the reST splitter before the view goes (the same order as Load()).
        text_->setParent(this);layout()->addWidget(text_);text_->show();
        delete Rst;delete RstBar;
        toolbar_=text_->createToolBar();if(!toolbar_)toolbar_=new QToolBar(this);
        toolbar_->setObjectName("viewToolbar");static_cast<QVBoxLayout*>(layout())->insertWidget(0,toolbar_);toolbar_->show();
        resetChrome();
        contribution_.viewId_=viewId_;contribution_.menuTitle_=tr("텍스트(&X)");
        modeMenu_=new QMenu(contribution_.menuTitle_,this);modeMenu_->setObjectName("textModeMenu");
        buildTextChrome(modeMenu_,true);buildTextViewItems(true);contribution_.menu_=modeMenu_;
        contribution_.menuActions_=toolbar_->actions();applyTheme();
    }
    void DocumentViewPane::selectTextLanguage(const QString& Name)
    {
        if (!text_) return;
        text_->setLanguage(Name);
        if (markdownEditing_) syncTextMode();
    }
    void DocumentViewPane::syncTextMode()
    {
        const auto Path = text_->currentFilePath();
        const auto* Profile = TextLexerRegistry::instance().profileForDisplayName(text_->currentLanguage());
        const bool Html = MarkdownDocumentView::IsHtmlPath(Path) && Profile && Profile->languageId == "html";
        const bool Markdown = Html || (Profile && Profile->languageId == "markdown");
        const bool Rst = Profile && Profile->languageId == "rst";
        if(markdown_ && (!Markdown || Html != markdown_->IsHtml()))detachMarkdown();
        if(!Rst && rst_)detachRst();
        if(Markdown && !markdown_){attachMarkdown(Path);contribution_.menuActions_=toolbar_->actions();applyTheme();}
        else if(Rst && !rst_){attachRst(Path);contribution_.menuActions_=toolbar_->actions();applyTheme();}
        else if(Markdown || Rst)return;
        if(InputWidget())InputWidget()->setFocus(Qt::OtherFocusReason);
        emit ViewStateChanged();
    }
    void DocumentViewPane::updateEpubMode() {
        auto* Bar=epubBar_.data();if(!Bar)return;const bool Editing=IsEpubEditing();
        if(auto* Read=Bar->findChild<QAction*>("epubRead")){const QSignalBlocker Block(Read);Read->setChecked(!Editing);}
        bool After=false;for(auto* Item:Bar->actions()){if(Item->objectName()=="epubEditSeparator")After=true;if(After)Item->setVisible(Editing);else if(Item->property("epubReaderItem").toBool())Item->setVisible(!Editing);}
        const auto Kind=Editing?DocumentViewKind::EpubEdit:DocumentViewKind::EpubRead;
        for(auto* Item:contribution_.viewActions_) {
            if(viewKinds::Has(Item))Item->setVisible(viewKinds::Applies(Item,Kind));
            if(Item->objectName()==QLatin1String("epubView.wrap")) {
                const auto* Source=epubEditor_?epubEditor_->SourceView():nullptr;
                const QSignalBlocker Block(Item);Item->setEnabled(Editing && Source);
                Item->setChecked(Source && Source->isWordWrapEnabled());
            }
        }
    }
    QToolBar* DocumentViewPane::PrimaryToolbar() const { if (video_) return video_->Toolbar(); return toolbar_ ? toolbar_ : epubBar_.data(); }
    void DocumentViewPane::ReturnToolbar()
    {
        auto* Bar = PrimaryToolbar();
        // 동영상의 도구 줄은 언제나 그 화면 안에 있다.
        if (!Bar || video_ || Bar->parentWidget() == this) return;
        const bool Hidden = Bar->isHidden();
        static_cast<QVBoxLayout*>(layout())->insertWidget(0, Bar);
        // 작업 공간이 다음에 줄을 맞출 때 다시 밖으로 옮긴다.
        Bar->setProperty("documentCommonLayout", QVariant());
        Bar->setVisible(!Hidden);
    }
    bool DocumentViewPane::Owns(const QWidget* Widget) const
    {
        const auto* Bar = PrimaryToolbar();
        return Widget && (Widget == this || isAncestorOf(Widget) || (Bar && (Bar == Widget || Bar->isAncestorOf(Widget))));
    }
    QString DocumentViewPane::ImageCaption(qint64 FileSize) const
    {
        if (!image_ || (reading_ && !reading_->isHidden())) return {};
        QStringList Parts;
        if (const auto Size = image_->ContentSize(); Size.isValid()) Parts << QStringLiteral("%1×%2 px").arg(Size.width()).arg(Size.height());
        const QStringList Fits{tr("원본 크기"), tr("창에 맞춤"), tr("너비 맞춤"), tr("높이 맞춤"), tr("늘림")};
        Parts << QString::number(image_->displayScalePercent(), 'f', 0) + " %" << Fits.value(int(image_->fitMode()));
        const auto* Target = qualityTarget();
        const auto Status = Target->QualityStatus();
        // 지금 쓰는 표본 방식과 꺼 둔 기능은 적지 않는다. 자세한 값은 화질 패널에 있다.
        Parts << tr("보기 품질: %1").arg(ImageFilterName(Status.filter_));
        if (Status.upscale_ != ImageUpscaleState::Off) Parts << ImageUpscaleStatus(Status);
        if (!Target->Adjustment().IsNeutral()) Parts << ImageAdjustmentStatus(Target->Adjustment());
        if (animation_ && animation_->Supported() && animation_->CurrentFrame() >= 0)
            Parts << (animation_->FrameCount() > 0 ? tr("프레임 %1 / %2").arg(animation_->CurrentFrame() + 1).arg(animation_->FrameCount()) : tr("프레임 %1").arg(animation_->CurrentFrame() + 1));
        Parts << image_->imageFormatName();
        if (FileSize > 0) Parts << QLocale().formattedDataSize(FileSize, 2, QLocale::DataSizeTraditionalFormat).replace("kB", "KB");
        if (!image_->RenderError().isEmpty()) Parts << tr("⚠ 이미지 표시 실패");
        Parts.removeAll(QString());
        return Parts.join(QStringLiteral(" · "));
    }
    bool DocumentViewPane::MarkdownSourceVisible()const{return markdown_ && markdown_->SourceVisible();}
    bool DocumentViewPane::PreviewSourceVisible()const{return markdown_?markdown_->SourceVisible():rst_ && rst_->SourceVisible();}
    QList<DocumentToolPanelItem> DocumentViewPane::TakeToolPanels()
    {
        // 화면마다 한 번만 넘긴다(두 번째부터는 빈 목록). 보여 달라는 요청은 이 칸의 신호로 모은다.
        QList<DocumentToolPanelItem> Items;
        if (video_) if (auto* Outline = video_->TakeOutline()) Items.append(DocumentToolPanelItem{"outline", Outline, {}, video_->OutlineToggle()});
        const auto Forward=[this](auto* Source){connect(Source,&std::remove_pointer_t<decltype(Source)>::ToolPanelRequested,this,&DocumentViewPane::ToolPanelRequested,Qt::UniqueConnection);};
        if(markdown_){const auto Taken=markdown_->TakeToolPanels();if(!Taken.isEmpty()){Forward(markdown_);Items<<Taken;}}
        if(rst_){const auto Taken=rst_->TakeToolPanels();if(!Taken.isEmpty()){Forward(rst_);Items<<Taken;}}
        if(epubEditor_){const auto Taken=epubEditor_->TakeToolPanels();if(!Taken.isEmpty()){Forward(epubEditor_);Items<<Taken;}}
        return Items;
    }
    bool DocumentViewPane::CanTakePreview()const{return (markdown_ && !markdown_->IsPreviewTaken() && !markdown_->IsPreviewOnly()) || (rst_ && !rst_->IsPreviewTaken() && !rst_->IsPreviewOnly());}
    QWidget* DocumentViewPane::TakePreview(){return markdown_?markdown_->TakePreview():rst_?rst_->TakePreview():nullptr;}
    void DocumentViewPane::ReturnPreview(){if(markdown_)markdown_->ReturnPreview();else if(rst_)rst_->ReturnPreview();}
    bool DocumentViewPane::IsPreviewTaken()const{return (markdown_ && markdown_->IsPreviewTaken()) || (rst_ && rst_->IsPreviewTaken());}
    void DocumentViewPane::SetImageFullscreen(bool Active)
    {
        if (image_) image_->SetDarkSurround(Active);
        // 패널 안 빠른 보기에서도 책은 어둡게 둔다: 옆 여백이 밝으면 어두운 쪽이 눈에 부신다.
        if (reading_) reading_->SetBackdrop(Active ? ImageReadingView::Backdrop::Dark
            : property("hc.quickPreview").toBool() ? ImageReadingView::Backdrop::DarkBooks : ImageReadingView::Backdrop::Theme);
    }
    void DocumentViewPane::TrimPreviewToolbar()
    {
        auto* Bar = PrimaryToolbar();
        if (!Bar) return;
        const auto Is = [](const QAction* Action, const char* Name) {
            // The icon key survives a theme refresh; an object name given later does not.
            return Action->objectName() == QLatin1String(Name) || Action->property("mv.toolbarActionKey").toString() == QLatin1String(Name);
        };
        static constexpr std::array Drop{"text.readOnly", "markdown.refresh", "rst.rebuild", "pdf.searchPrev", "pdf.searchNext", "epubEdit", "epubRead", "epubFullscreen"};
        // Markdown · reST 의 소스 도구는 텍스트에서 가져온 것이라 이름이 같다.
        static constexpr std::array Source{"textToolbar.replace", "text.replaceBar", "textToolbar.wordWrap", "text.wordWrap", "textToolbar.whitespace", "text.whitespace", "textToolbar.minimap", "text.minimap"};
        for (auto* Action : Bar->actions()) {
            const auto Among = [&](const auto& Names) { return std::any_of(Names.begin(), Names.end(), [&](const char* Name) { return Is(Action, Name); }); };
            if (Among(Drop) || (HasPreview() && Among(Source))) Bar->removeAction(Action);
        }
        // 스크롤 동기화와 배율은 나란히 볼 때만 보인다. 미리보기만 볼 때의 배율은 상태 줄에서 고른다.
        // 숨긴 동작은 꺼진 동작이 되어 단축키도 막히므로, 도구 줄에는 대신하는 단추를 둔다.
        splitTools_.clear();
        if (markdown_) markdown_->SimplifyOutline(); else if (rst_) rst_->SimplifyOutline();
        if (HasPreview()) {
            const QAction* Last = nullptr;
            for (auto* Action : Bar->actions()) {
                const auto Name = Action->objectName();
                const bool Zoom = Name.endsWith(QLatin1String(".zoomOut")) || Name.endsWith(QLatin1String(".zoomIn"));
                if (Zoom || Name.endsWith(QLatin1String(".syncScroll"))) {
                    auto* Stand = new QAction(Action->icon(), Action->text(), Bar);
                    Stand->setToolTip(Action->toolTip()); Stand->setCheckable(Action->isCheckable()); Stand->setChecked(Action->isChecked());
                    Stand->setProperty("documentIconName", Action->property("documentIconName"));
                    connect(Stand, &QAction::triggered, Action, &QAction::trigger);
                    connect(Action, &QAction::toggled, Stand, &QAction::setChecked);
                    Stand->setProperty("hc.standsFor", QVariant::fromValue<QObject*>(Action));
                    const auto* Button = qobject_cast<QToolButton*>(Bar->widgetForAction(Action));
                    const auto Style = Button ? Button->toolButtonStyle() : Qt::ToolButtonIconOnly;
                    Bar->insertAction(Action, Stand); Bar->removeAction(Action);
                    if (auto* Made = qobject_cast<QToolButton*>(Bar->widgetForAction(Stand))) Made->setToolButtonStyle(Style);
                    if (Zoom && Last && Last->isSeparator()) splitTools_.append(const_cast<QAction*>(Last));
                    splitTools_.append(Stand); Last = Stand;
                    continue;
                }
                Last = Action;
            }
        }
        // A group that lost its buttons leaves no line behind.
        const QAction* Before = nullptr;
        for (auto* Action : Bar->actions()) {
            if (Action->isSeparator() && (!Before || Before->isSeparator())) { Bar->removeAction(Action); continue; }
            Before = Action;
        }
        if (Before && Before->isSeparator()) Bar->removeAction(const_cast<QAction*>(Before));
        const auto Label = [&](std::initializer_list<const char*> Names, const QString& Text) {
            for (auto* Action : Bar->actions()) if (std::any_of(Names.begin(), Names.end(), [&](const char* Name) { return Is(Action, Name); })) {
                Action->setText(Text);
                Action->setProperty("mv.toolbarActionTextBehavior", int(ToolbarIcons::TextBehavior::PreserveText));
                if (auto* Button = qobject_cast<QToolButton*>(Bar->widgetForAction(Action))) Button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            }
        };
        Label({"textToolbar.find", "text.find", "markdown.find", "rst.find"}, tr("찾기"));
        Label({"pdf.toggleToc"}, tr("썸네일 · 목차 패널"));
        Label({"pdf.toggleAnnotations"}, tr("주석 도구"));
        Label({"epubPrevious"}, tr("이전 화면"));
        Label({"epubNext"}, tr("다음 화면"));
        if (auto* Field = Bar->findChild<QLineEdit*>("pdfSearchField")) {
            Field->setFixedWidth(240);
            Field->addAction(ToolbarIcons::iconByName("search"), QLineEdit::LeadingPosition)->setProperty("documentIconName", "search");
        }
    }
    namespace
    {
        constexpr int PreviewIcon = 16, PreviewIconGap = 4;
        // 가로로 긴 칸에서는 왼쪽 정사각형에만 그린다: 스타일은 글자를 그림 칸 바로 뒤에 둔다. 메뉴처럼 정사각형으로
        // 그리는 곳에서는 원래 그림과 같다.
        class LeadingIconEngine final : public QIconEngine
        {
        public:
            explicit LeadingIconEngine(QIcon Source) : source_(std::move(Source)) {}
            void paint(QPainter* Painter, const QRect& Rect, QIcon::Mode Mode, QIcon::State State) override
            { source_.paint(Painter, QRect(Rect.topLeft(), QSize(qMin(Rect.width(), Rect.height()), Rect.height())), Qt::AlignCenter, Mode, State); }
            QPixmap pixmap(const QSize& Size, QIcon::Mode Mode, QIcon::State State) override { return scaledPixmap(Size, Mode, State, 1); }
            QPixmap scaledPixmap(const QSize& Size, QIcon::Mode Mode, QIcon::State State, qreal Scale) override
            {
                QPixmap Result(Size); Result.fill(Qt::transparent);
                const int Side = qMin(Size.width(), Size.height());
                auto Glyph = source_.pixmap(QSizeF(Side / Scale, Side / Scale).toSize(), Scale, Mode, State); Glyph.setDevicePixelRatio(1);
                QPainter(&Result).drawPixmap((Side - Glyph.width()) / 2, (Size.height() - Glyph.height()) / 2, Glyph);
                return Result;
            }
            QIconEngine* clone() const override { return new LeadingIconEngine(source_); }
        private:
            QIcon source_;
        };
    }
    void DocumentViewPane::FitPreviewToolbar()
    {
        auto* Bar = PrimaryToolbar();
        if (!Bar) return;
        const auto Font = fm::style::pixelFont(font(), 12);
        const int Control = qMax(24, QFontMetrics(Font).height() + 8);
        // 단추의 그림 칸은 막대가 정한다. 글자 없는 단추의 그림은 이 칸의 가운데에 온다.
        Bar->setIconSize(QSize(PreviewIcon + PreviewIconGap, PreviewIcon));
        Bar->setProperty(fm::style::props::kToolBarItemSpacing, 4);
        Bar->setFixedHeight(Control);
        if (auto* Items = Bar->layout()) { Items->setSpacing(4); Items->setContentsMargins(0, 0, 0, 0); }
        for (auto* Button : Bar->findChildren<QToolButton*>()) {
            if (Button->objectName() == QLatin1String("qt_toolbar_ext_button") || qobject_cast<QLineEdit*>(Button->parentWidget())) continue;
            const bool Labelled = Button->toolButtonStyle() == Qt::ToolButtonTextBesideIcon;
            if (auto* Action = Button->defaultAction(); Labelled && Action && !Action->icon().isNull() && Action->property("hc.leadingIcon").toLongLong() != Action->icon().cacheKey()) {
                Action->setIcon(QIcon(new LeadingIconEngine(Action->icon())));
                Action->setProperty("hc.leadingIcon", Action->icon().cacheKey());
            }
            Button->setFont(Font);
            Button->setFixedHeight(Control);
            if (Button->toolButtonStyle() == Qt::ToolButtonIconOnly && !Button->menu()) Button->setFixedWidth(Control);
        }
        for (auto* Field : Bar->findChildren<QLineEdit*>()) Field->setFixedHeight(Control);
        syncSplitTools();
    }
    void DocumentViewPane::syncSplitTools()
    {
        const bool Split = (markdown_ && markdown_->IsSplit()) || (rst_ && rst_->IsSplit());
        for (const auto& Tool : splitTools_) {
            if (!Tool) continue;
            if (Tool->isVisible() != Split) Tool->setVisible(Split);
            // 설정을 다시 읽을 때는 신호 없이 바뀐다.
            if (auto* Source = qobject_cast<QAction*>(Tool->property("hc.standsFor").value<QObject*>()); Source && Tool->isCheckable()) Tool->setChecked(Source->isChecked());
        }
    }
    void DocumentViewPane::SetPreviewOnly(bool Enabled){if(markdown_)markdown_->SetPreviewOnly(Enabled);else if(rst_)rst_->SetPreviewOnly(Enabled);}
    QTreeView* DocumentViewPane::OutlineView()const{return markdown_?markdown_->OutlineView():rst_?rst_->OutlineView():nullptr;}
    bool DocumentViewPane::IsPreviewOnly()const{return markdown_?markdown_->IsPreviewOnly():rst_ && rst_->IsPreviewOnly();}
    void DocumentViewPane::GoToLine(int Line)
    {
        if(rst_){rst_->GoToLine(Line);return;}
        if(!text_ || !text_->Backend() || Line<1)return;
        if(markdown_ && !markdown_->SourceVisible())markdown_->Run("markdown.source");
        auto* Backend=static_cast<ScintillaQtDirectBackend*>(text_->Backend());
        const qintptr Last=qMax<qintptr>(0,Backend->Send(SCI_GETLINECOUNT)-1),Target=qMin<qintptr>(qMax<qintptr>(0,Line-1),Last);
        Backend->Send(SCI_ENSUREVISIBLEENFORCEPOLICY,Target);Backend->Send(SCI_GOTOLINE,Target);Backend->Send(SCI_SCROLLCARET);
        Backend->widget()->setFocus(Qt::OtherFocusReason);emit ViewStateChanged();
    }
    DocumentViewKind DocumentViewPane::Kind() const
    {
        if (IsVideo()) return DocumentViewKind::Video;
        if (IsSqlite()) return DocumentViewKind::Sqlite;
        if (UsesDocumentWebHelper()) return DocumentViewKind::Hwp;
        if (IsEpub()) return IsEpubEditing() ? DocumentViewKind::EpubEdit : DocumentViewKind::EpubRead;
        if (markdown_) return markdown_->SourceVisible() ? DocumentViewKind::MarkdownEdit : DocumentViewKind::MarkdownPreview;
        if (rst_) return rst_->SourceVisible() ? DocumentViewKind::RstEdit : DocumentViewKind::RstPreview;
        if (viewId_ == "pdf") return DocumentViewKind::Pdf;
        if (viewId_ == "image") {
            // A book (archive/folder) read one page at a time is still a comic; only webtoon changes the vocabulary.
            if (reading_ && !reading_->isHidden()) return reading_->State()["mode"].toInt() == 2 ? DocumentViewKind::Webtoon : DocumentViewKind::Comic;
            return DocumentViewKind::Image;
        }
        return DocumentViewKind::Text;
    }
    bool DocumentViewPane::CanRunViewCommand(const QString& Id)const {
        if (bookReader_ && (Id == "image.volumeNext" || Id == "image.volumePrevious")) return true;
        if (video_) return Id.startsWith("hc.video.");
        if (canvas_) return canvas_->CanRun(Id);
        if(Id=="text.goToLine")return text_ && text_->findChild<QAction*>("text.goToLine");
        // pdf.zoom* and image.zoom* are the keyboard commands of the shared view zoom.
        if(Id=="pdf.zoomIn" || Id=="pdf.zoomOut" || Id=="pdf.zoomReset")return pdf_ != nullptr;
        if(Id=="image.zoomIn" || Id=="image.zoomOut" || Id=="image.zoomReset")return image_ != nullptr;
        if(Id=="view.zoomIn" || Id=="view.zoomOut" || Id=="view.zoomReset")return text_ || pdf_ || image_;
        // 쪽으로 이동 · 찾기 open the status picker and the toolbar field.
        if(Id=="pdf.goToPage" || Id=="pdf.find" || Id=="pdf.findNext" || Id=="pdf.findPrev")return pdf_ != nullptr;
        if(Id.startsWith("image.watermark") || Id=="image.goToPage" || Id=="image.bookmarkSave" || Id=="image.bookmarkOpen")return reading_ && !reading_->isHidden();
        // Copy of a PDF selection, the displayed image or the current reading page.
        if(Id=="edit.copy" && sqlite_)return sqlite_->HasSelection();
        if(Id.startsWith("sqlite."))return sqlite_ && sqlite_->CanRunCommand(Id);
        if(Id=="edit.copy")return (reading_ && !reading_->isHidden()) ? reading_->HasPresentationImage() : image_ ? !image_->ContentSize().isEmpty() : (view_ && !text_ && view_->canCopy());
        if(Id.startsWith("markdown."))return markdown_ && markdown_->CanRun(Id);
        if(Id.startsWith("rst."))return rst_ && rst_->CanRun(Id);
        if(Id.startsWith("epubEdit.") || Id.startsWith("epubTree.") || Id.startsWith("epubSource."))return IsEpubEditing() && epubEditor_->CanRunCommand(Id);
        // Every image pane owns a reading view; a single image steps through its folder while it is hidden.
        if(Id=="image.fullscreen" || Id=="image.animation" || Id=="image.upscaleToggle" || Id=="image.qualityPanel")return image_ != nullptr;
        if(Id=="image.export")return qualityTarget() && !property("hc.compactPreview").toBool() && !qualityTarget()->QualityStatus().source_.isEmpty();
        if(DocumentShortcutRegistry::ScopeOf(Id) == "image.basic")
            return image_ && reading_ && reading_->isHidden();
        if(Id.startsWith("image."))return image_ && reading_ && (!reading_->isHidden() || ((Id=="image.next" || Id=="image.previous") && !image_->IsEditing()));
        return Id.startsWith("pdf.") && pdf_ && QStringList{"pdf.pageNext","pdf.pagePrevious","pdf.first","pdf.last"}.contains(Id);
    }
    void DocumentViewPane::SetSlideshow(bool Running) {
        if(!Running){if(SlideshowRunning()){slideshow_->stop();emit ViewStateChanged();}return;}
        if(!image_)return;
        if(!slideshow_){
            slideshow_=new QTimer(this);slideshow_->setInterval(3000);
            connect(slideshow_,&QTimer::timeout,this,[this]{
                // An edited image would ask to save at every step; stop instead.
                if(!image_ || image_->isModified() || image_->IsEditing()){SetSlideshow(false);return;}
                slideshowStep_=true;const bool Stepped=RunViewCommand(QStringLiteral("image.next"));slideshowStep_=false;
                if(!Stepped)SetSlideshow(false);
            });
        }
        slideshow_->start();emit ViewStateChanged();
    }
    bool DocumentViewPane::SlideshowRunning() const { return slideshow_ && slideshow_->isActive(); }
    bool DocumentViewPane::BuildRemoteProject(const RemoteSphinxProject& Project)
    {
        if (!rst_) return false;
        rst_->BuildRemoteProject(Project);
        return true;
    }
    bool DocumentViewPane::RunViewCommand(const QString& Id) {
        if (bookReader_ && (Id == "image.volumeNext" || Id == "image.volumePrevious")) {
            bookReader_->Step(Id == "image.volumeNext" ? 1 : -1);
            return true;
        }
        if (video_) return video_->Execute(Id);
        if (canvas_) return canvas_->Run(Id);
        if(!CanRunViewCommand(Id))return false;
        // A manual step ends the slideshow; its own timer steps with slideshowStep_ set.
        if(!slideshowStep_ && (Id==QLatin1String("image.next") || Id==QLatin1String("image.previous")))SetSlideshow(false);
        if(Id=="text.goToLine"){text_->findChild<QAction*>("text.goToLine")->trigger();return true;}
        if(Id.startsWith("pdf.zoom") || Id.startsWith("image.zoom"))return RunViewCommand(QStringLiteral("view.")+Id.mid(Id.indexOf('.')+1));
        if(Id.startsWith("view.zoom")) {
            const int Step=Id=="view.zoomIn"?1:Id=="view.zoomOut"?-1:0;
            if(text_)text_->Zoom(Step);
            else if(pdf_){if(Step)pdf_->setZoomLevel(pdf_->zoomLevel()*(Step>0?1.25:0.8));else pdf_->setZoomLevel(100);}
            else if(reading_ && !reading_->isHidden()){if(Step)reading_->Zoom(Step>0?1.25:0.8);else reading_->SetFit(0);}
            else if(image_){if(Step)image_->ZoomBy(Step>0?1.25:0.8);else image_->setZoomLevel(100);}
            emit ViewStateChanged();return true;
        }
        if(Id=="pdf.goToPage" || Id=="image.goToPage"){emit StatusPickerRequested("page");return true;}
        if(Id=="pdf.find"){pdf_->FocusSearchField();return true;}
        if(Id=="pdf.findNext"){pdf_->searchNext();return true;}
        if(Id=="pdf.findPrev"){pdf_->searchPrev();return true;}
        if(Id=="image.bookmarkSave"){if (bookReader_) reading_->ToggleBookmark(); else reading_->Bookmark();return true;}
        if (bookReader_ && Id == "pdf.pagePrevious" && bookReader_->DismissEnd()) return true;
        if (bookReader_ && Id == "pdf.pageNext" && pdf_->LastVisiblePage() + 1 == pdf_->totalPageCount()) {
            bookReader_->TurnEnd(); return true;
        }
        if(Id=="image.bookmarkOpen"){reading_->OpenBookmark();return true;}
        if(Id.startsWith("sqlite."))return sqlite_->RunCommand(Id);
        if(Id=="edit.copy" && sqlite_) {
            if(sqliteBroker_){emit ClipboardRequested("copy");return true;}
            QGuiApplication::clipboard()->setText(sqlite_->SelectionText());return true;
        }
        if(Id=="edit.copy") {
            if(view_ && view_->ClipboardRestricted()){emit ClipboardRequested("copy");return true;}
            if(reading_ && !reading_->isHidden()){QGuiApplication::clipboard()->setImage(reading_->CurrentImage());return true;}
            // 이미지 복사: the selection when there is one, otherwise the displayed image.
            if(image_ && image_->SelectionSize().isEmpty()){QGuiApplication::clipboard()->setImage(image_->Content());return true;}
            return view_->copySelection();
        }
        if(Id.startsWith("markdown.")){auto* Action=markdown_->Toolbar()->findChild<QAction*>(Id);if(Action && Action->isCheckable())Action->trigger();else markdown_->Run(Id);return true;}
        if(Id.startsWith("rst.")){rst_->Trigger(Id);return true;}
        if(Id.startsWith("epubEdit.") || Id.startsWith("epubTree.") || Id.startsWith("epubSource."))return epubEditor_->RunCommand(Id);
        if(Id=="image.animation"){if(auto* Play=findChild<QAction*>("imageAnimation"))Play->trigger();return true;}
        if(Id=="image.upscaleToggle" || Id=="image.qualityPanel" || Id=="image.export")return runQualityCommand(Id);
        if (Id == "image.slideshow") { SetSlideshow(!SlideshowRunning()); return true; }
        if (Id == "image.basicFitWindow") { image_->setFitMode(QImageView::FitToWindow); return true; }
        if (Id == "image.basicFitWidth") { image_->setFitMode(QImageView::FitWidth); return true; }
        if (Id == "image.basicFitHeight") { image_->setFitMode(QImageView::FitHeight); return true; }
        if (Id == "image.basicStretch") { image_->setFitMode(QImageView::StretchToWindow); return true; }
        if (Id.startsWith("image.")) {
            if (reading_ && !reading_->isHidden()) return reading_->RunCommand(Id);
            if (Id == "image.next" || Id == "image.previous") return image_->StepImage(Id == "image.next" ? 1 : -1);
            return false;
        }
        if(Id=="pdf.pageNext")pdf_->nextPage();else if(Id=="pdf.pagePrevious")pdf_->previousPage();else if(Id=="pdf.first")pdf_->goToPage(0);else pdf_->goToPage(pdf_->totalPageCount()-1);return true;
    }
    void DocumentViewPane::SetShortcutBindings(const QJsonObject& Bindings){shortcutBindings_=Bindings;if(markdown_)markdown_->SetShortcutBindings(Bindings);if(rst_)rst_->SetShortcutBindings(Bindings);if(epubEditor_)epubEditor_->SetShortcutBindings(Bindings);}
    void DocumentViewPane::DiscardEpubRecovery(){if(epubEditor_)epubEditor_->DiscardRecovery();}
    void DocumentViewPane::SetEpubRecoveryEnabled(bool Enabled){if(epubEditor_)epubEditor_->SetRecoveryEnabled(Enabled);}
    void DocumentViewPane::CheckpointEpub(){if(epubEditor_)epubEditor_->Checkpoint();}
    void DocumentViewPane::LocateEpub(const QString& Locator){
        if(!epub_||Locator.isEmpty())return;
        // Same readiness gate as the reload retry above; private reading never moves to a recorded place.
        auto* Restore=new QTimer(epub_);Restore->setInterval(150);auto Attempts=std::make_shared<int>(0);
        connect(Restore,&QTimer::timeout,epub_,[this,Restore,Attempts,Locator]{
            const auto State=epub_->ViewState();
            if(bookReader_ || ++*Attempts>400 || State["status"]=="error" || State["readingProfile"].toObject()["privateReading"].toBool()){Restore->stop();Restore->deleteLater();return;}
            if(State["status"]=="ready" && State["readingStateLoaded"].toBool() && !State["readingStateRestoring"].toBool() && epub_->ReaderAction("locate",Locator)){Restore->stop();Restore->deleteLater();}
        });Restore->start();
    }
    QJsonObject DocumentViewPane::PdfPosition()const{
        if(!pdf_)return {};
        QJsonObject Position{{"page",ViewState()["page"].toInt()},{"zoomMode",int(pdf_->zoomMode())},{"zoomLevel",pdf_->zoomLevel()}};
        if(const auto* Area=pdf_->findChild<QScrollArea*>()){Position["x"]=Area->horizontalScrollBar()->value();Position["y"]=Area->verticalScrollBar()->value();}
        return Position;
    }
    QString DocumentViewPane::EpubDraftPath()const{return epubEditor_?epubEditor_->DraftPath():QString{};}
    bool DocumentViewPane::EpubDraftCurrent()const{return !epubEditor_ || epubEditor_->DraftCurrent();}
    bool DocumentViewPane::EpubDraftEnabled()const{return epubEditor_ && epubEditor_->DraftEnabled();}
    void DocumentViewPane::FlushEpubWorkspace(){if(epubEditor_ && epubEditor_->IsReady())epubEditor_->FlushWorkspace();}
    bool DocumentViewPane::CanEditEpub()const{return epubEditingAllowed_ && epubEditor_ && epubEditor_->IsReady();}
    bool DocumentViewPane::PrepareEpubSave(bool SaveAs){return !CanEditEpub() || epubEditor_->PrepareSave(SaveAs);}
    bool DocumentViewPane::CanSaveEpub()const{return CanEditEpub() && epubEditor_->IsValidated();}
    bool DocumentViewPane::CanPrepareEpubSave()const{return CanEditEpub() && epubEditor_->CanPrepareSave();}
    EpubProcessView* DocumentViewPane::currentEpub()const{return epubEditor_ && epubEditor_->PreviewView()?epubEditor_->PreviewView():epub_;}
    bool DocumentViewPane::editEpub(const QString& Locator,int Chapter) {
        if(!epubEditingAllowed_ || !epub_ || epubClosing_)return false;
        if(!epubEditor_){
            epubEditor_=new EpubSourceEditor(epubBytes_,epubPath_,this,epubSourceHash_);layout()->addWidget(epubEditor_);
            epubEditor_->SetReadingLocator(Locator.isEmpty()?epub_->ViewState()["locator"].toString():Locator);epubEditor_->ConfigurePreview(epubRuntime_,Chapter<0?epub_->ViewState()["chapterIndex"].toInt(-1):Chapter);
            connect(epubEditor_,&EpubSourceEditor::Changed,this,&DocumentViewPane::ContentChanged);
            connect(epubEditor_,&EpubSourceEditor::SearchRequested,this,&DocumentViewPane::SearchRequested);
            connect(epubEditor_,&EpubSourceEditor::StatusChanged,this,&DocumentViewPane::ViewStateChanged);
            // Context menus, shortcuts and preference reloads also change the source view settings.
            connect(epubEditor_->SourceView(),&QTextView::statusChanged,this,&DocumentViewPane::updateEpubMode);
            const auto InitialFocus=std::make_shared<bool>(true);
            connect(epubEditor_,&EpubSourceEditor::StateChanged,this,[this,InitialFocus]{
                if(*InitialFocus && epubEditor_->IsReady()){
                    *InitialFocus=false;const auto Root=GetAncestor(reinterpret_cast<HWND>(window()->winId()),GA_ROOT);
                    bool SearchFocus=false;for(auto* Widget=QApplication::focusWidget();Widget;Widget=Widget->parentWidget())if(Widget->objectName()=="documentSearchPanel"){SearchFocus=true;break;}
                    // A book whose tab was left while the editor loaded must not take the keyboard from the shown tab.
                    if(!SearchFocus && isVisible() && IsEpubEditing() && GetAncestor(GetForegroundWindow(),GA_ROOT)==Root && !QApplication::activePopupWidget() && !QApplication::activeModalWidget())Focus();
                }
                emit ViewStateChanged();
            });
            connect(epubEditor_,&EpubSourceEditor::SaveRequested,this,&DocumentViewPane::EpubSaveRequested);connect(epubEditor_,&EpubSourceEditor::PreviewCommitted,this,[this]{epubEditor_->show();epub_->hide();epub_->RequestClose();});
            connect(epubEditor_,&EpubSourceEditor::EscapeRequested,this,&DocumentViewPane::EscapeRequested);connect(epubEditor_,&EpubSourceEditor::FullscreenRequested,this,&DocumentViewPane::FullscreenRequested);
            connect(epubEditor_,&EpubSourceEditor::HostCommandRequested,this,&DocumentViewPane::HostCommandRequested,Qt::QueuedConnection);
            // Editing commands join the EPUB toolbar after a marker; reader mode hides them.
            if(auto* Bar=epubBar_.data()) {
                Bar->addSeparator()->setObjectName("epubEditSeparator");bool Spaced=false;
                for(auto* Item:epubEditor_->ToolbarActions()) {
                    if(Item->isSeparator() && !Spaced){auto* Spacer=new QWidget(Bar);Spacer->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);Bar->addWidget(Spacer);Spaced=true;continue;}
                    Bar->addAction(Item);auto* Button=qobject_cast<QToolButton*>(Bar->widgetForAction(Item));if(!Button)continue;
                    if(Item->menu())Button->setPopupMode(QToolButton::InstantPopup);
                }
            }
            epubEditor_->SetShortcutBindings(shortcutBindings_);
        }
        if(auto* Action=Part<QAction>("epubEdit")){const QSignalBlocker Block(Action);Action->setChecked(true);}
        // Normalize native activation before hiding a focused foreign reader.
        // Otherwise Windows can select another child as the active window.
        const auto Root=GetAncestor(reinterpret_cast<HWND>(window()->winId()),GA_ROOT);
        const bool WasActive=GetAncestor(GetForegroundWindow(),GA_ROOT)==Root;
        if(WasActive){QApplication::setActiveWindow(window());SetActiveWindow(Root);SetFocus(Root);}
        epub_->hide();epubEditor_->show();epubEditor_->SetSourceVisible(true);updateEpubMode();
        if(WasActive && GetAncestor(GetForegroundWindow(),GA_ROOT)==Root)Focus();return true;
    }
    QByteArray DocumentViewPane::Content() const { return serializeContent(nullptr); }
    TextSnapshot DocumentViewPane::CaptureTextSnapshot() const
    {
        if (!text_) return {};
        if (!textSnapshot_ || snapshotEncoding_ != encoding_ || snapshotBom_ != bom_) {
            // Not the text of the editor: a view with split long lines shows line feeds that the document does not have.
            textSnapshot_ = text_->SearchText().WithFormatOf(MakeDocumentTextSnapshot({}, encoding_, bom_));
            snapshotEncoding_ = encoding_; snapshotBom_ = bom_;
        }
        const auto Default = text_->detectedLineEnding();
        statusEol_ = QLatin1String(textSnapshot_->LineEndingName(Default == QTextView::CRLF ? "CRLF" : Default == QTextView::CR ? "CR" : "LF"));
        return *textSnapshot_;
    }
    QByteArray DocumentViewPane::serializeContent(std::optional<storage::Error>* Error) const
    {
        if(text_){
            const auto Snapshot = CaptureTextSnapshot();
            const auto Failure = Snapshot.SerializationError();
            if (Error && !Failure.empty()) *Error = storage::Error{storage::ErrorCategory::InvalidRequest, Failure};
            return QByteArray::fromStdString(Snapshot.SerializedBytes());
        }
        return pdf_?pdf_->SerializeContent():image_?(image_->isModified()?image_->SerializeContent():originalImageBytes_):QByteArray{};
}
    DocumentViewPane::SessionSerialization DocumentViewPane::SerializeSession() const
    {
        hc::startup::Span InputTrace("input.text.serialize");
        SessionSerialization Result;
        if(video_)Result.bytes_="video";
        else if(epub_)Result.bytes_="epub:"+(epubEditor_?epubEditor_->SessionIdentity():epubSourceHash_).toHex();
        else if(pdf_) {
            Result.bytes_ = pdf_->CleanSessionIdentity();
            if (Result.bytes_.isEmpty()) Result.bytes_ = serializeContent(&Result.error_);
        }
        else if(!image_)Result.bytes_=serializeContent(&Result.error_);
        else if(!image_->isModified())Result.bytes_="image:"+originalImageHash_.toHex();
        else if(const auto Bytes=image_->SerializeContent();!Bytes.isEmpty())Result.bytes_="image:"+hc::crypto::Sha256::Hash(Bytes).toHex();
        return Result;
    }
    std::optional<TextRecoveryState> DocumentViewPane::CaptureTextRecovery(QByteArray& Bytes, bool IncludeText) const
    {
        if (!text_ || text_->isLimitedPreviewMode() || text_->isContentTruncated() || !text_->Parts().Empty() || text_->isLoading()) return std::nullopt;
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(text_->Backend());
        if (!Backend) return std::nullopt;
        if (IncludeText) Bytes = text_->Content().toUtf8();
        TextRecoveryState State;
        State.encoding_ = encoding_.toStdString(); State.bom_ = bom_; State.lineEnding_ = text_->detectedLineEnding() == QTextView::CRLF ? "CRLF" : text_->detectedLineEnding() == QTextView::CR ? "CR" : "LF";
        State.anchor_ = Backend->Send(SCI_GETANCHOR); State.caret_ = Backend->Send(SCI_GETCURRENTPOS);
        // Top document line plus the wrapped row inside it: word wrap keeps the exact vertical position.
        if (pendingTextScroll_) {
            // A restored tab can be saved again before its source editor is ever shown.
            State.firstLine_ = pendingTextScroll_->firstLine_;
            State.firstSubLine_ = pendingTextScroll_->firstSubLine_;
            State.xOffset_ = pendingTextScroll_->xOffset_;
        } else {
            const auto Visible = Backend->Send(SCI_GETFIRSTVISIBLELINE);
            State.firstLine_ = Backend->Send(SCI_DOCLINEFROMVISIBLE, Visible);
            State.firstSubLine_ = qMax<qintptr>(0, Visible - Backend->Send(SCI_VISIBLEFROMDOCLINE, State.firstLine_));
            State.xOffset_ = Backend->Send(SCI_GETXOFFSET);
        }
        // The restored copy's extension selects the view; Markdown must come back as Markdown.
        State.suffix_ = markdown_ ? "md" : rst_ ? "rst" : "txt";
        return State;
    }
    bool DocumentViewPane::RestoreTextRecovery(const RecoverySnapshot& Record, const std::shared_ptr<hc::text::TextDocumentLoader>& Loaded, qsizetype Utf16Count)
    {
        if (!text_ || !Record.text_ || CanonicalEncodingName(QString::fromStdString(Record.text_->encoding_)).isEmpty()) return false;
        if (Record.native_ && (!Loaded || Loaded->Length() != qint64(Record.native_->Size()))) return false;
        const auto& State = *Record.text_;
        encoding_ = QString::fromStdString(State.encoding_); bom_ = State.bom_; eol_ = QString::fromStdString(State.lineEnding_);
        const auto Path = QString::fromStdString(Record.document_.source_.localPath_);
        if (Record.native_) {
            const unsigned Ending = eol_ == "CRLF" ? TextSnapshot::HasCRLF : eol_ == "CR" ? TextSnapshot::HasCR : TextSnapshot::HasLF;
            if (!text_->LoadContent({}, Path, encoding_, {}, eol_, Ending, Utf16Count, Loaded)) return false;
            textSnapshot_ = *Record.native_; snapshotEncoding_ = encoding_; snapshotBom_ = bom_;
            static_cast<ScintillaQtDirectBackend*>(text_->Backend())->AdoptTextSnapshot(*textSnapshot_);
        } else {
            const auto Text = QString::fromUtf8(Record.bytes_);
            text_->LoadContent(Text, Path, encoding_, Text.toUtf8(), eol_);
        }
        RestoreTextPosition(State); text_->Backend()->setModified(true);
        if (markdown_) markdown_->Refresh(true);
        emit ViewStateChanged(); return true;
    }
    void DocumentViewPane::AttachRemote(std::shared_ptr<RemoteDocument> Document, bool Viewer, const TextInput& Input)
    {
        if (!toolbar_) {
            toolbar_ = new QToolBar(this);
            toolbar_->setObjectName("viewToolbar");
            static_cast<QVBoxLayout*>(layout())->insertWidget(0, toolbar_);
        }
        auto* Spacer = new QWidget(toolbar_);
        Spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        toolbar_->addWidget(Spacer);
        auto* Server = new fm::ui::ConnectionChip(Viewer ? Document->name_ : tr("%1에 저장").arg(Document->name_),
            Document->server_.peer_ ? fm::style::Glyph::Network : Viewer ? fm::style::Glyph::None : fm::style::Glyph::Server, !Viewer, toolbar_);
        Server->setObjectName(Viewer ? "remoteViewerConnection" : "documentRemoteServer");
        Server->setToolTip(Document->display_);
        if (!Viewer) connect(Server, &QPushButton::clicked, this, [this] { emit SaveRequested(); });
        toolbar_->addWidget(Server);
        // Count the pane border and toolbar layout in the 16 DIP window inset.
        constexpr int PaneBorder = 1;
        auto Margins = toolbar_->contentsMargins();
        Margins.setRight(qMax(0, 16 - PaneBorder - toolbar_->layout()->contentsMargins().right()));
        toolbar_->setContentsMargins(Margins);
        if (canvas_) canvas_->Attach(Document);
        if (text_ && Document->paged_)
            new RemoteViewport(text_, toolbar_, std::move(Document), Input,
                [this] { emit TextMetricsChanged(); }, [this] { emit RetryRequested(); });
    }

    void DocumentViewPane::LockText()
    {
        if (text_) text_->setProperty("documentReadOnlySource", true);
        SetReadOnly(true);
    }
    void DocumentViewPane::RestoreTextPosition(const TextRecoveryState& State)
    {
        if (!text_ || !text_->Backend()) return;
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(text_->Backend());
        const auto Boundary = [&](std::int64_t Position) {
            auto At = qBound<qintptr>(0, Position, Backend->Send(SCI_GETLENGTH));
            while (At > 0 && (Backend->Send(SCI_GETCHARAT, At) & 0xc0) == 0x80) --At;
            return At;
        };
        // Selection uses byte positions and can be restored before the viewport has a size.
        Backend->Send(SCI_SETSELECTION, Boundary(State.caret_), Boundary(State.anchor_));
        Backend->Send(SCI_CHOOSECARETX);
        pendingTextScroll_ = State;
        restoreTextScroll();
    }
    void DocumentViewPane::restoreTextScroll()
    {
        if (!pendingTextScroll_ || !text_ || !text_->Backend()) return;
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(text_->Backend());
        if (!Backend->widget()->isVisible()) return;
        const auto State = *std::exchange(pendingTextScroll_, std::nullopt);
        const auto Line = qBound<qintptr>(0, State.firstLine_, Backend->Send(SCI_GETLINECOUNT) - 1);
        // Scintilla keeps the document line and sub-row while its display rows finish wrapping.
        Backend->Send(SCI_SCROLLVERTICAL, Line, State.firstSubLine_);
        Backend->Send(SCI_SETXOFFSET, State.xOffset_);
    }
    bool DocumentViewPane::eventFilter(QObject* Watched, QEvent* Event)
    {
        // Switching from preview to source can show the editor while the pane stays visible.
        if (Event->type() == QEvent::Show && pendingTextScroll_ && text_ && text_->Backend() && Watched == text_->Backend()->widget())
            QTimer::singleShot(0, this, [this] { restoreTextScroll(); });
        return QWidget::eventFilter(Watched, Event);
    }
    QByteArray DocumentViewPane::SessionContent() const { return SerializeSession().bytes_; }
    DocumentEncoder DocumentViewPane::CaptureSave(const QString& Destination,bool SaveEpubOriginal,std::optional<QByteArray> Content,std::optional<storage::Error> ContentError) const
    {
        if(epubEditor_)return epubEditor_->CaptureSave(Destination,SaveEpubOriginal);
        // The session owns the exact serialized revision already. Capturing it
        // avoids reading/decoding/re-encoding the entire source again for Ctrl+S.
        // The caller passes the verdict produced with those bytes: the pane's latest
        // serialization may belong to an edit that was rejected and undone.
        if(text_ && Content)return [Bytes=std::move(*Content),Error=std::move(ContentError)](storage::OperationContext Context)->storage::Result<QByteArray>{
            if(auto Stop=Context.Check({"document"}))return *Stop;
            // Unrepresentable source stays editable as UTF-8 in the session, but
            // those fallback bytes must never be written as the requested encoding.
            if(Error)return *Error;
            return Bytes;
        };
        if(text_)return [Snapshot=CaptureTextSnapshot()](storage::OperationContext Context)->storage::Result<QByteArray>{
            if(auto Stop=Context.Check({"document"}))return *Stop;
            const auto Failure = Snapshot.SerializationError();
            if (!Failure.empty()) return storage::Error{storage::ErrorCategory::InvalidRequest, Failure};
            return QByteArray::fromStdString(Snapshot.SerializedBytes());
        };
        const bool Reading=reading_ && !reading_->isHidden();
        if(image_ || Reading) {
            const bool KeepOriginal=!Reading && !originalImageBytes_.isEmpty() && !image_->isModified() && quality_<0 && QFileInfo(Destination).suffix().compare(QFileInfo(originalImagePath_).suffix(),Qt::CaseInsensitive)==0;
            // Capture the visible page before navigation can change it. A byte-preserving save needs no pixels.
            const auto Image=KeepOriginal ? QImage{} : (Reading ? reading_->CurrentImage() : image_->Content());
            return [Image,Format=QFileInfo(Destination).suffix().toLatin1(),Quality=quality_,
                    Original=KeepOriginal?originalImageBytes_:QByteArray{}](storage::OperationContext Context)->storage::Result<QByteArray>{
                if(auto Stop=Context.Check({"document"}))return *Stop;
                if(!Original.isEmpty())return Original;
                QByteArray Bytes;QBuffer Buffer(&Bytes);Buffer.open(QIODevice::WriteOnly);
                if(Image.isNull() || !Image.save(&Buffer,Format.constData(),Quality))return storage::Error{storage::ErrorCategory::Unsupported,"document-serialization-or-format"};
                return Bytes;
            };
        }
        // PDF's adapter owns a GUI-bound document; detach its serialized bytes here.
        const auto Result=Export(Destination,SaveEpubOriginal);
        return [Result](storage::OperationContext){return Result;};
    }
    void DocumentViewPane::CommitSaved(const QString& Path,const QByteArray& Bytes,const QByteArray& Content,const QByteArray& Hash,bool Current)
    {
        if(epubEditor_){epubEditor_->CommitSaved(Path,Content,Hash);epubBytes_=Bytes;epubPath_=Path;return;}
        if (text_ && !Path.isEmpty()) {
            // A new suffix triggers language detection. Ordinary saves keep the manual selection.
            text_->SetFilePath(Path);
            syncTextMode();
        }
        if(markdown_)markdown_->SetPath(Path);
        if(rst_){rst_->SetPath(Path);rst_->NotifySaved();}
        // The session has compared the completed snapshot with current content.
        // Repeating that serialization here stalls source input on save completion.
        if(Current)Commit(Path,Bytes);
    }
    void DocumentViewPane::ReportSaveFailure(const QByteArray& Content,const QString& Error)
    {
        if(epubEditor_)epubEditor_->ReportSaveFailure(Content,Error);
    }
    storage::Result<QByteArray> DocumentViewPane::Export(const QString& Destination,bool SaveEpubOriginal) const
    {
        if(epub_)return epubEditor_?epubEditor_->Export(Destination,SaveEpubOriginal):storage::Result<QByteArray>{storage::Error{storage::ErrorCategory::Unsupported,"epub-read-only"}};
        if(reading_&&!reading_->isHidden()){
            const auto Image=reading_->CurrentImage();if(Image.isNull())return storage::Error{storage::ErrorCategory::Unavailable,"image-page-not-ready"};
            QByteArray Bytes;QBuffer Buffer(&Bytes);Buffer.open(QIODevice::WriteOnly);
            if(!Image.save(&Buffer,QFileInfo(Destination).suffix().toLatin1().constData(),quality_))return storage::Error{storage::ErrorCategory::Unsupported,"document-serialization-or-format"};return Bytes;
        }
        if(text_)return EncodeDocumentText(text_->Content(),encoding_,bom_);
        const auto Suffix=QFileInfo(Destination).suffix();
        auto Bytes=pdf_?pdf_->SerializeContent():image_?(!image_->isModified() && quality_ < 0
            && Suffix.compare(QFileInfo(originalImagePath_).suffix(),Qt::CaseInsensitive)==0
            ? originalImageBytes_ : image_->SerializeContent(Suffix.toLatin1(),quality_)):QByteArray{};
        if(Bytes.isEmpty())return storage::Error{storage::ErrorCategory::InvalidRequest,"document-serialization-or-format"};
        return Bytes;
    }
    bool DocumentViewPane::HasLoadingPreview() const {
        return loadingPreview_ && !loadingPreview_->isHidden()
            && !static_cast<LoadingImagePreview*>(loadingPreview_)->image_.isNull();
    }
    bool DocumentViewPane::ImagePresentationReady() const {
        // Presentation is independent of editing, prefetch and refinement work.
        // Do not wait for a paint event: the host is still hiding this surface.
        if(HasLoadingPreview())return true;
        if(viewId_!="image")return false;
        if(reading_&&!reading_->isHidden())return reading_->HasPresentationImage();
        return image_ && image_->HasDisplayImage();
    }
    bool DocumentViewPane::IsBusy() const {
        if(epub_){const auto State=currentEpub()->ViewState();if(epubEditor_ && epubEditor_->Snapshot()["recoveryBusy"].toBool())return true;if(CanEditEpub())return epubEditor_->Snapshot()["validating"].toBool() || (epubClosing_ && !epubEditor_->IsPreviewClosed());return !State["retired"].toBool()&&(epubClosing_||State["status"]!="ready");}
        if(sqlite_)return sqlite_->IsBusy();
        if(hwp_&&!hwp_->IsClosed()) {
            const auto* Document=hwp_->Document();
            return hwp_->IsBusy()||(!Document&&hwp_->Error().isEmpty())
                ||(Document&&(Document->IsBusy()||Document->Snapshot().lifecycle_==DocumentLifecycle::Opening));
        }
        return (reading_&&!reading_->isHidden()&&reading_->IsBusy())||(image_&&image_->IsRendering())||(pdf_&&pdf_->IsRendering());
    }
    bool DocumentViewPane::RequestClose(){if(video_)video_->Cancel();if(sqlite_)return sqlite_->RequestClose();if(epub_){epubClosing_=true;epub_->RequestClose();const bool PreviewClosed=!epubEditor_ || epubEditor_->RequestPreviewClose();return epub_->ViewState()["retired"].toBool() && PreviewClosed && (!epubEditor_ || !epubEditor_->Snapshot()["recoveryBusy"].toBool());}if(!hwp_)return true;hwp_->RequestClose();return hwp_->IsClosed();}
    bool DocumentViewPane::IsEditing() const {return image_&&image_->IsEditing();}
    bool DocumentViewPane::IsEpubEditing() const {return epubEditor_&&epubEditor_->IsSourceVisible();}
    bool DocumentViewPane::CanUndo() const {if(epubEditor_)return IsEpubEditing()&&epubEditor_->CanUndo();return text_?static_cast<ScintillaQtDirectBackend*>(text_->Backend())->Send(SCI_CANUNDO):image_&&image_->CanUndo();}
    bool DocumentViewPane::CanRedo() const {if(epubEditor_)return IsEpubEditing()&&epubEditor_->CanRedo();return text_?static_cast<ScintillaQtDirectBackend*>(text_->Backend())->Send(SCI_CANREDO):image_&&image_->CanRedo();}
    void DocumentViewPane::Undo(){if(epubEditor_){if(IsEpubEditing())epubEditor_->Undo();}else if(text_)static_cast<ScintillaQtDirectBackend*>(text_->Backend())->Send(SCI_UNDO);else if(image_)image_->undoEdit();}
    void DocumentViewPane::Redo(){if(epubEditor_){if(IsEpubEditing())epubEditor_->Redo();}else if(text_)static_cast<ScintillaQtDirectBackend*>(text_->Backend())->Send(SCI_REDO);else if(image_)image_->redoEdit();}
    void DocumentViewPane::Commit(const QString& Path, const QByteArray& Bytes)
    {
        if(epubEditor_){epubEditor_->Commit(Path,Bytes);epubBytes_=Bytes;epubPath_=Path;}
        if(markdown_)markdown_->SetPath(Path);
        if(rst_ && !Path.isEmpty())rst_->SetPath(Path);
        if(text_)text_->CommitContent();if(pdf_)pdf_->CommitContent();
        if(image_) {
            if (!Path.isEmpty() && !Bytes.isEmpty()) {
                originalImageHash_ = QByteArray::fromHex(SessionContent().mid(6));
                originalImageBytes_ = Bytes; originalImagePath_ = Path;
            }
            image_->CommitContent();
        }
    }
    void DocumentViewPane::Focus(){
        // Tab switches, loads and commands all end here; a Ctrl+Q preview the user has not entered keeps out.
        if(previewKeepsPanelKeyboard())return;
        const auto Native=reinterpret_cast<HWND>(window()->internalWinId());
        if(isVisible() && Native && GetAncestor(GetForegroundWindow(),GA_ROOT)==GetAncestor(Native,GA_ROOT)
            && !QApplication::activeModalWidget() && !QApplication::activePopupWidget()){
            if(QApplication::activeWindow()!=window())QApplication::setActiveWindow(window());
            SetActiveWindow(GetAncestor(Native,GA_ROOT));
        }
        if (canvas_) { canvas_->Widget()->setFocus(); return; }
        if(markdown_){markdown_->Focus();return;}
        if(rst_){rst_->Focus();return;}
        if(IsEpubEditing())epubEditor_->SourceInput()->isVisible()?epubEditor_->SourceInput()->setFocus():epubEditor_->setFocus();else if(epub_)currentEpub()->FocusInput();else if(hwp_)hwp_->setFocus(Qt::OtherFocusReason);else if(video_)video_->setFocus();else if(sqlite_)sqlite_->FocusInput();else if(reading_&&!reading_->isHidden())reading_->setFocus();else if(text_)text_->Backend()->widget()->setFocus();else if(image_){image_->show();image_->setFocus(Qt::OtherFocusReason);}else if(view_)view_->setFocus();
    }
    bool DocumentViewPane::previewKeepsPanelKeyboard() const
    {
        // The EPUB reader activates its own window when asked for the keyboard, which takes HyperCommander's;
        // keys typed there never reach HyperCommander.
        return PreviewKeepsPanelKeyboard(this);
    }
    bool DocumentViewPane::ReleaseNativeFocus(){
        // An out-of-process view is never Qt's focus widget, so hiding the pane moves nothing: Win32 leaves
        // the keyboard in the hidden foreign window, and that process ignores the window's shortcuts.
        // editEpub normalizes the same way before it hides a focused reader.
        const auto Focus=GetFocus();
        if(!Focus || GetWindowThreadProcessId(Focus,nullptr)==GetCurrentThreadId())return false;
        QWidget* Owner=nullptr;const auto Desktop=GetDesktopWindow();
        for(auto Window=Focus;Window && Window!=Desktop && !Owner;Window=GetAncestor(Window,GA_PARENT))Owner=QWidget::find(reinterpret_cast<WId>(Window));
        if(!Owner || (Owner!=this && !isAncestorOf(Owner)))return false;
        // The keyboard goes to this window, not its root: a hosted viewer's root is HyperCommander's window.
        const auto Native=reinterpret_cast<HWND>(window()->winId());const auto Root=GetAncestor(Native,GA_ROOT);
        // Another application in front keeps its keyboard.
        if(!Root || GetAncestor(GetForegroundWindow(),GA_ROOT)!=Root || QApplication::activeModalWidget() || QApplication::activePopupWidget())return false;
        QApplication::setActiveWindow(window());
        if(GetWindowThreadProcessId(Root,nullptr)==GetCurrentThreadId())SetActiveWindow(Root);
        SetFocus(Native);
        return GetFocus()==Native;
    }
    void DocumentViewPane::SetReadOnly(bool Enabled){Enabled=Enabled || video_ || (text_ && property("hc.compactPreview").toBool() && !property("hc.documentTab").toBool()) || (markdown_ && markdown_->IsHtmlReader());readOnly_=Enabled;if(markdown_)markdown_->SetReadOnly(Enabled);if(rst_)rst_->SetReadOnly(Enabled);if(text_)text_->setReadOnly(Enabled);if(view_&&!text_)view_->setEnabled(!Enabled);}
    void DocumentViewPane::SetClipboardBroker(bool Enabled)
    {
        sqliteBroker_=Enabled;if(sqlite_)sqlite_->SetClipboardBrokered(Enabled);
        if(view_)view_->RestrictClipboard(Enabled);
        if(!Enabled||!text_)return;
        // The workspace intercepts brokered commands. Remove native Scintilla
        // clipboard key bindings and popup/drop paths inside restricted hosts.
        auto* Backend=static_cast<ScintillaQtDirectBackend*>(text_->Backend());Backend->Send(SCI_USEPOPUP,SC_POPUP_NEVER);
        static_assert(hc::defaults::edit::NativeControl==(SCMOD_CTRL<<16));
        static_assert(hc::defaults::edit::NativeKeyInsert==SCK_INSERT);
        for(auto Key:hc::defaults::edit::NativeBrokerClipboardKeys)Backend->Send(SCI_CLEARCMDKEY,Key);
        Backend->widget()->setAcceptDrops(false);
    }
    void DocumentViewPane::ReloadSqlitePreferences()
    {
        if(!sqlite_)return;
        // 설정 › SQLite › 글꼴(설계 4.5): 결과 표 · 스키마는 화면 글꼴이 기본, 쿼리 편집기는 텍스트 편집기 글꼴을 따른다.
        AppSettings Settings;
        const auto FontFrom=[&](const QString& Family,int Size){QFont Font=font();if(!Family.isEmpty()){hc::fonts::RegisterBundledFonts(Family);Font.setFamily(Family);}if(Size>=6&&Size<=72)Font.setPointSize(Size);return Font;};
        const bool FollowText=Settings.value("sqlite/font/editorFollowText").toBool();
        const auto Editor=FollowText?FontFrom(Settings.value("textView/fontFamily").toString(),Settings.value("textView/fontSize").toInt())
            :FontFrom(Settings.value("sqlite/font/editorFamily").toString(),Settings.value("sqlite/font/editorSizePt").toInt());
        hc::sqlite::ViewFonts Fonts;Fonts.mono_=Editor;Fonts.monoValues_=Settings.value("sqlite/font/gridMonoValues").toBool();
        const auto Grid=Settings.value("sqlite/font/grid").toString();
        if(Grid=="editor"){Fonts.customGrid_=true;Fonts.grid_=Editor;}
        else if(Grid=="custom"){Fonts.customGrid_=true;Fonts.grid_=FontFrom(Settings.value("sqlite/font/gridFamily").toString(),Settings.value("sqlite/font/gridSizePt").toInt());}
        if(Settings.value("sqlite/font/schema").toString()=="custom"){Fonts.customSchema_=true;Fonts.schema_=FontFrom(Settings.value("sqlite/font/schemaFamily").toString(),Settings.value("sqlite/font/schemaSizePt").toInt());}
        sqlite_->ApplyFonts(Fonts);
        // 설정 › SQLite › 편집기 · 실행(설계 4.5).
        hc::sqlite::QueryPreferences Query;
        Query.schemaColors_=Settings.value("sqlite/editor/schemaColors").toBool();Query.statementBar_=Settings.value("sqlite/editor/statementBar").toBool();
        Query.selectionFirst_=Settings.value("sqlite/run/currentScope").toString()!="statement";Query.confirmUnbounded_=Settings.value("sqlite/run/confirmUnboundedWrite").toBool();
        Query.rowLimit_=qBound(0,Settings.value("sqlite/run/rowLimit").toInt(),1000000);
        Query.autoComplete_=Settings.value("sqlite/completion/auto").toBool();Query.completeDelayMs_=qBound(0,Settings.value("sqlite/completion/delayMs").toInt(),2000);
        Query.upperKeywords_=Settings.value("sqlite/completion/keywordCase").toString()!="lower";Query.initialsMatch_=Settings.value("sqlite/completion/match").toString()!="prefix";
        Query.joinFirst_=Settings.value("sqlite/completion/joinFirst").toBool();Query.callTips_=Settings.value("sqlite/completion/callTips").toBool();
        Query.historyEnabled_=Settings.value("sqlite/history/enabled").toBool();Query.historyLimit_=qBound(1,Settings.value("sqlite/history/limit").toInt(),10000);
        Query.restoreTabs_=Settings.value("sqlite/history/restoreTabs").toBool();
        Query.manualCommit_=Settings.value("sqlite/run/commitMode").toString()=="manual";
        Query.cells_.nullText_=Settings.value("sqlite/grid/nullText").toString();if(Query.cells_.nullText_.isEmpty())Query.cells_.nullText_=QStringLiteral("NULL");
        Query.cells_.longText_=qBound(32,Settings.value("sqlite/grid/longText").toInt(),100000);Query.cells_.mismatch_=Settings.value("sqlite/grid/mismatch").toBool();
        Query.cells_.alignNumbers_=Settings.value("sqlite/grid/alignNumbers").toBool();Query.cells_.blobPreview_=Settings.value("sqlite/grid/blob").toString()!="summary";
        Query.showSqlBeforeCommit_=Settings.value("sqlite/edit/showSql").toBool();Query.confirmDelete_=Settings.value("sqlite/edit/confirmDelete").toBool();
        Query.backupBeforeRebuild_=Settings.value("sqlite/edit/backup").toBool();
        Query.busyTimeoutMs_=qBound(0,Settings.value("sqlite/open/busyTimeoutMs").toInt(),600000);Query.foreignKeys_=Settings.value("sqlite/open/foreignKeys").toBool();
        Query.loadExtension_=Settings.value("sqlite/open/loadExtension").toBool();
        const auto Count=Settings.value("sqlite/open/countRows").toString();Query.countRows_=Count=="always"?1:Count=="never"?2:0;
        // 암호화 (SEE) · 빠른 보기(설계 8). 키 저장소는 실행 기록과 같은 프로필 폴더의 sqlite-keys.dat.
        const auto KeyFormat=Settings.value("sqlite/see/keyFormat").toString();
        Query.seeFormat_=KeyFormat=="key"?hc::sqlite::KeyFormat::Raw:KeyFormat=="hexkey"?hc::sqlite::KeyFormat::Hex:hc::sqlite::KeyFormat::Text;
        Query.backupBeforeRekey_=Settings.value("sqlite/see/backupBeforeRekey").toBool();Query.saveKeyDefault_=Settings.value("sqlite/see/saveByDefault").toBool();
        Query.trySavedKeys_=Settings.value("sqlite/see/trySavedKeys").toBool();Query.previewSavedKeys_=Settings.value("sqlite/quickView/useSavedKeys").toBool();
        // 실행 기록 · 쿼리 탭 보관은 문서 창 설정 파일 옆(sqlite/…)에 둔다(설계 5.5).
        sqlite_->SetProfileDirectory(QFileInfo(Settings.fileName()).absolutePath());
        sqlite_->ApplyQueryPreferences(Query);
    }
    bool DocumentViewPane::OwnsSqliteScope(const QString& Scope, QWidget* Focus) const { return sqlite_ && sqlite_->OwnsShortcutScope(Scope, Focus); }
    bool DocumentViewPane::SqliteDirty() const { return sqlite_ && sqlite_->HasPending(); }
    bool DocumentViewPane::CommitSqlite() { return sqlite_ && sqlite_->Commit(); }
    bool DocumentViewPane::RefreshSqlite() { return sqlite_ && sqlite_->CanRunCommand(QStringLiteral("sqlite.refresh")) && sqlite_->RunCommand(QStringLiteral("sqlite.refresh")); }
    void DocumentViewPane::applyTheme()
    {
        if(!view_)return;const auto& Theme=fm::style::ThemeManager::instance();
        // Palette-change delivery can lag the theme signal, especially for
        // inactive tabs. Resolve from the new theme before updating child views.
        setPalette(Theme.colors().toPalette());
        const auto Dark=fm::style::isDarkVariant(Theme.effectiveVariant());
        if(markdown_)markdown_->ReloadPreferences();
        if(rst_)rst_->ReloadPreferences();
        ThemeManager::instance().setTheme(Dark?ThemeManager::Dark:ThemeManager::Light);view_->setTheme(Dark?QBaseView::Dark:QBaseView::Light);
        // Actions are created before the workspace applies its palette. Refresh
        // normal/off glyphs too; a Light icon otherwise disappears on Dark.
        for(auto* Action:findChildren<QAction*>())ToolbarIcons::refreshAction(Action);
        if(auto* Bar=PrimaryToolbar();Bar && Bar->parentWidget()!=this){for(auto* Action:Bar->findChildren<QAction*>())ToolbarIcons::refreshAction(Action);FitPreviewToolbar();}
        if (text_) {
            // Text preferences own the final font. Applying the product mono font
            // first performs an unnecessary layout (and an alias scan if absent).
            if (::AppSettings().value("textView/fontFamily").toString().isEmpty()) {
                auto Font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
                if (!Theme.monoFontFamily().isEmpty()) Font.setFamily(Theme.monoFontFamily());
                Font.setPixelSize(Theme.monoFontPx()); text_->setEditorFont(Font);
            }
            text_->ReloadPreferences();
            if (property("hc.documentTab").toBool()) {
                auto* Backend = static_cast<ScintillaQtDirectBackend*>(text_->Backend());
                Backend->Send(SCI_SETEDGEMODE, EDGE_NONE);
                Backend->Send(SCI_SETWRAPVISUALFLAGS, SC_WRAPVISUALFLAG_NONE);
            }
        }
    }
    QList<DocumentStatusField> DocumentViewPane::StatusFields() const
    {
        if(video_)return video_->StatusFields();
        if(markdown_&&!markdown_->SourceVisible())return markdown_->StatusFields();
        if(rst_&&!rst_->SourceVisible())return rst_->StatusFields();
        QList<DocumentStatusField> Fields;
        const auto Add = [&](QString Id, QString Text, bool Essential = true, QString Compact = {}, QString Detail = {}, QString Command = {}) {
            if(!Text.isEmpty())Fields.append(DocumentStatusField{Id,Text,Compact,Detail,Command,Essential});
        };
        // A field that opens its picker (OpenStatusPicker); Trailing starts the right-aligned group.
        const auto Pick = [&](QString Id, QString Text, bool Essential = true, bool Trailing = false, QString Compact = {}, QString Detail = {}) {
            if(Text.isEmpty())return;Fields.append(DocumentStatusField{Id,Text,Compact,Detail,{},Essential,Trailing,true});
        };
        // The same three fields for an image, a comic and a webtoon.
        const auto PickQuality = [&] {
            const auto* Target = qualityTarget();
            const auto Status = Target->QualityStatus();
            Pick("resample", ImageFilterStatus(Status), false);
            Pick("upscale", ImageUpscaleStatus(Status), false);
            Pick("adjustment", ImageAdjustmentStatus(Target->Adjustment()), false);
            Pick("exportResult", exportStatus(), true, true);
        };
        const auto Number = [](qint64 Value) { return QLocale().toString(Value); };
        if (canvas_) {
            const auto &Sheet = canvas_->sheet_;
            if (Sheet.pdf_) Add("page", tr("쪽 %1 / %2").arg(Sheet.page_ + 1).arg(Sheet.pages_));
            else Add("size", tr("%1 × %2 px").arg(Sheet.original_.width()).arg(Sheet.original_.height()));
            Add("zoom", QString::number(canvas_->Percent()) + " %");
            return Fields;
        }
        if(text_) {
            auto* Backend=static_cast<ScintillaQtDirectBackend*>(text_->Backend());
            const auto Position=Backend->Send(SCI_GETCURRENTPOS);
            const int Line=int(Backend->Send(SCI_LINEFROMPOSITION,Position))+1, Column=int(Backend->Send(SCI_GETCOLUMN,Position))+1;
            const auto Total=text_->isContentTruncated()?tr("부분"):Number(int(Backend->Send(SCI_GETLINECOUNT)));
            if (text_->property("remoteStart").isValid()) {
                const auto Base = text_->property("remoteLine").toLongLong();
                auto Bytes = qint64(Position);
                if (Base < 0 && encoding_ != "UTF-8") {
                    QStringEncoder Encoder(encoding_.toLatin1().constData());
                    const QByteArray Raw = Encoder(QString::fromUtf8(Backend->textRangeUtf8(0, Position)));
                    Bytes = Raw.size();
                }
                Add("position", Base < 0
                    ? tr("%1바이트 · 열 %2").arg(Number(text_->property("remoteStart").toLongLong() + Bytes)).arg(Column)
                    : tr("줄 %1 · 열 %2").arg(Number(Base + Line)).arg(Column));
            } else Pick("position",tr("줄 %1 / %2 · 열 %3").arg(Line).arg(Total).arg(Column),true,false,QString("%1:%2 / %3").arg(Line).arg(Column).arg(Total),tr("전체 %1자 · UTF-16 코드 단위").arg(Number(text_->characterCount())));
            const auto Selected=text_->selectedCharacterCount();
            if(Selected<0)Add("selection",tr("선택 계산 중"),true,{},tr("선택한 글자 수를 세고 있습니다."));
            else if(Selected)Add("selection",tr("선택 %1자").arg(Number(Selected)),true,{},tr("선택 문자 수 · UTF-16 코드 단위"));
            if(text_->isContentTruncated()||text_->isLimitedPreviewMode())Add("partial",tr("부분 로드"));
            const auto EncodingLabel=EncodingInfo(encoding_).label_.isEmpty()?encoding_:EncodingInfo(encoding_).label_;
            Pick("language",text_->currentLanguage().isEmpty()?tr("일반 텍스트"):text_->currentLanguage(),false,true);
            Pick("encoding",EncodingLabel+(bom_?tr(" (BOM)"):QString{}),true,false,encoding_+(bom_?" BOM":""),CanonicalEncodingName(readEncoding_)!=CanonicalEncodingName(encoding_)?tr("다음 저장부터 %1(으)로 변환").arg(EncodingLabel):QString{});
            Pick("eol",statusEol_=="MIXED"?tr("혼합"):statusEol_);
            Pick("indent",text_->useTabs()?tr("탭 %1").arg(text_->tabWidth()):tr("공백 %1").arg(text_->tabWidth()),false);
            if(!text_->isReadOnly())Add("insert",Backend->Send(SCI_GETOVERTYPE)?tr("덮어쓰기"):tr("삽입"),false);
        } else if(pdf_) {
            const int First=pdf_->currentPage()+1,Last=pdf_->LastVisiblePage()+1;
            Pick("page",tr("쪽 %1 / %2").arg(Last>First?QStringLiteral("%1–%2").arg(First).arg(Last):QString::number(First)).arg(pdf_->totalPageCount()));
            if(pdf_->totalSearchResultCount()>0)Add("search",tr("찾기 %1 / %2").arg(pdf_->currentSearchResultIndex()).arg(pdf_->totalSearchResultCount()));
            const auto Fit=pdf_->zoomMode();
            const auto FitText=Fit==QPDFView::FitWidth?tr("너비 맞춤"):Fit==QPDFView::FitHeight?tr("높이 맞춤"):Fit==QPDFView::FitPage?tr("쪽 맞춤"):QString{};
            const auto ZoomText=QString::number(pdf_->zoomLevel(),'f',0)+" %";
            Pick("zoom",FitText.isEmpty()?ZoomText:ZoomText+" · "+FitText,true,true,ZoomText);
            const QStringList Layouts{tr("한 쪽"),tr("연속 스크롤"),tr("두 쪽")};
            Pick("pdfLayout",Layouts.value(int(pdf_->viewMode()))+(pdf_->viewMode()==QPDFView::TwoPageSpread?(pdf_->spreadReadingDirection()==QPDFView::RightToLeft?tr(" · 우 → 좌"):tr(" · 좌 → 우")):QString{}),false);
            Pick("rotation",tr("회전 %1°").arg(pdf_->viewRotation()),false);
            const auto PageSize=pdf_->CurrentPageSize();
            // 포인트로 적힌 A4 는 209.9 mm 가 된다. 정수에 가까우면 정수로 적는다.
            const auto Length=[](double Points){const double Value=Points*25.4/72;return QString::number(Value,'f',qAbs(Value-qRound(Value))<.15?0:1);};
            if(PageSize.isValid())Add("pageSize",tr("%1 × %2 mm").arg(Length(PageSize.width()),Length(PageSize.height())),false);
            Add("format","PDF",false);
        } else if(reading_&&!reading_->isHidden()) {
            const auto State=reading_->State();const bool Webtoon=State["mode"].toInt()==ImageReadingView::Webtoon;
            const bool Presented=!Webtoon && State["presentedPage"].toInt(-1)>=0;
            const auto First=(Presented?State["presentedPage"].toInt():State["page"].toInt())+1;
            const auto Last=(Presented?State["presentedLastPage"].toInt():State["lastPage"].toInt(State["page"].toInt()))+1;
            const auto Range=Last>First?QString("%1–%2").arg(First).arg(Last):QString::number(First);
            const auto Count=State["discoveringPages"].toBool()?tr("확인 중"):QString::number(State["pageCount"].toInt());
            if(Webtoon)Pick("page",tr("이미지 %1 / %2 · %3 %").arg(Range,Count).arg(qRound(State["relative"].toDouble()*100)),true,false,QString("%1 / %2").arg(Range,Count));
            else Pick("page",tr("쪽 %1 / %2").arg(Range,Count));
            if(State["split"].toBool())Add("split",tr("분할 %1").arg(State["part"].toInt()+1),false);
            if(State["private"].toBool())Add("private",tr("읽기 기록 저장 안 함"));
            Add("pageName",QDir::toNativeSeparators(State[Presented?"presentedName":"pageName"].toString()),false);
            const auto Direction=State["rtl"].toBool()?tr("왼쪽←오른쪽"):tr("왼쪽→오른쪽");
            if(Webtoon)Pick("webtoon",tr("세로 연속 · 간격 %1 px").arg(State["gap"].toInt()),true,true,tr("세로 연속"));
            else Pick("spread",(State["mode"].toInt()==ImageReadingView::Comic?tr("두 쪽"):tr("한 쪽"))+" · "+Direction,true,true,State["rtl"].toBool()?tr("← 읽기"):tr("→ 읽기"));
            const QStringList Fits{tr("원본 크기"),tr("창에 맞춤"),tr("너비 맞춤"),tr("높이 맞춤")};
            Pick("fit",Fits.value(State["fit"].toInt()));
            PickQuality();
            Add("bookmark",State["bookmark"].toObject().isEmpty()?tr("책갈피 없음"):tr("책갈피 있음"),false);
            const auto PageError = State["pageError"].toString();
            const auto ReaderError = State["error"].toString();
            if (!PageError.isEmpty()) Add("viewError", tr("⚠ 현재 이미지 표시 실패"), true, {}, PageError);
            else if (!ReaderError.isEmpty()) Add("viewError", ReaderError, true, {}, ReaderError);
            else if(!State["pageWarning"].toString().isEmpty()||!State["listingWarning"].toString().isEmpty())
                Add("viewWarning",tr("⚠ 이미지 읽기 경고"),true,{},State["pageWarning"].toString()+"\n"+State["listingWarning"].toString());
        } else if(image_) {
            const auto Size=image_->ContentSize();
            if(Size.isValid())Add("dimensions",QString("%1 × %2 px").arg(Size.width()).arg(Size.height()),true,QString("%1×%2").arg(Size.width()).arg(Size.height()));
            const QStringList Fits{tr("원본 크기"),tr("창에 맞춤"),tr("너비 맞춤"),tr("높이 맞춤"),tr("늘림")};
            const auto ZoomText=QString::number(image_->displayScalePercent(),'f',0)+" %";
            Pick("fit",ZoomText+" · "+Fits.value(int(image_->fitMode())),true,true,ZoomText);
            Pick("imageMode",tr("일반 이미지"),false);
            PickQuality();
            if(animation_&&animation_->Supported()) {
                Add("playing",animation_->Playing()?tr("재생 중"):tr("일시정지"),true,{},{},"status.play");
                if(animation_->CurrentFrame()>=0)Add("frame",animation_->FrameCount()>0?tr("프레임 %1 / %2").arg(animation_->CurrentFrame()+1).arg(animation_->FrameCount()):tr("프레임 %1").arg(animation_->CurrentFrame()+1));
            }
            const auto Selection=image_->SelectionSize();
            if(!Selection.isEmpty())Add("selection",tr("선택 %1 × %2 px").arg(Selection.width()).arg(Selection.height()),true,QString("%1×%2 px").arg(Selection.width()).arg(Selection.height()));
            const auto Color=image_->imageColorDescription();
            Add("format",image_->imageFormatName()+(Color.isEmpty()?QString{}:" · "+Color),false);
            if(!image_->RenderError().isEmpty())Add("viewError",tr("⚠ 이미지 표시 실패"),true,{},image_->RenderError());
        } else if(IsEpubEditing()&&epubEditor_) return epubEditor_->StatusFields();
        else if(epub_) {
            // Prototype: 1장 / 5장 (picker) · 장내 2 / 7화면 · 책 약 3 % · 장 제목 … 읽기 방식 · 단 (picker) · 글자 (picker) · EPUB.
            const auto State=currentEpub()->ViewState(); const auto Profile=State["profile"].toObject();
            // 빠른 보기는 장 제목과 진행률만 앞에 둔다. 화면 수와 글자 크기는 읽기 설정에 있다.
            const bool Brief=property("hc.quickPreview").toBool() && !State["chapterTitle"].toString().isEmpty() && State.contains("progress") && !State["readerBusy"].toBool();
            if(Brief)Pick("chapter",QStringLiteral("%1 · %2 %").arg(State["chapterTitle"].toString()).arg(qRound(State["progress"].toDouble()*100)),true,false,{},tr("%1장 / %2장").arg(State["chapterIndex"].toInt()+1).arg(State["chapterCount"].toInt()));
            else {
            if(State["chapterCount"].toInt()>0)Pick("chapter",tr("%1장 / %2장").arg(State["chapterIndex"].toInt()+1).arg(State["chapterCount"].toInt()));
            QString Where;
            if(State["readerBusy"].toBool())Where=tr("쪽 계산 중…");
            else if(State["chapterScreens"].toInt()>0&&Profile["layout"]!="scroll")Where=tr("장내 %1 / %2화면").arg(State["chapterScreen"].toInt()).arg(State["chapterScreens"].toInt());
            else if(State["chapterPages"].toInt()>0&&Profile["layout"]!="scroll")Where=tr("장내 %1 / %2화면").arg(State["chapterPage"].toInt()).arg(State["chapterPages"].toInt());
            if(State.contains("progress"))Where+=(Where.isEmpty()?QString():QStringLiteral(" · "))+tr("책 약 %1 %").arg(qRound(State["progress"].toDouble()*100));
            Add("position",Where,true,{},tr("장내 화면은 현재 글꼴 · 창 크기 · 단 수 기준이고, 책 진행률은 장 위치로 추정합니다."));
            Add("chapterTitle",State["chapterTitle"].toString(),false);
            }
            const QStringList Columns{tr("자동 단"),tr("1단"),tr("2단")};
            Pick("epubLayout",(Profile["layout"]=="paginated"?tr("가로 페이지"):tr("세로 스크롤"))+QStringLiteral(" · ")+Columns.value(Profile["columns"].toInt()),true,true,Profile["layout"]=="paginated"?tr("가로"):tr("세로"));
            if(!Brief && Profile["size"].toDouble()>0)Pick("font",tr("글자 %1 px").arg(Profile["size"].toDouble()),false);
            Add("format","EPUB",false);
            if(!State["readerMessage"].toString().isEmpty())Add("readerMessage",tr("⚠ 읽기 오류"),true,{},State["readerMessage"].toString());
        } else if(hwp_) Add("format",viewId_.toUpper());
        else if(sqlite_) for(const auto& Item:sqlite_->StatusItems())Fields.append(DocumentStatusField{Item.id_,Item.text_,Item.compact_,Item.detail_,{},Item.essential_,Item.trailing_,false,Item.warning_});
        if(markdown_) {
            // Prototype (source · split): 줄 · 열 · 보기 방식 | 언어 · 인코딩 · … · 미리보기 배율 · 렌더링.
            // The view mode joins the leading group; the rest follows the text tail.
            for(const auto& Field:markdown_->StatusFields()) {
                if(Field.id_!="markdown.viewMode"){Fields.append(Field);continue;}
                const auto Tail=std::find_if(Fields.begin(),Fields.end(),[](const DocumentStatusField& Item){return Item.trailing_;});
                Fields.insert(Tail,Field);
            }
        }
        if(rst_) {
            // 시안( 소스 · 나란히 ): 줄 · 열 · 보기 방식 | 언어 · 인코딩 · … · 프로젝트 · 미리보기 · 진단 · 환경.
            for(const auto& Field:rst_->StatusFields()) {
                if(Field.id_!="rst.viewMode"){Fields.append(Field);continue;}
                const auto Tail=std::find_if(Fields.begin(),Fields.end(),[](const DocumentStatusField& Item){return Item.trailing_;});
                Fields.insert(Tail,Field);
            }
        }
        return Fields;
    }
    void DocumentViewPane::RunStatusCommand(const QString& Id)
    {
        if(Id.startsWith("markdown.") || Id.startsWith("rst.")){RunViewCommand(Id);return;}
        if(Id=="epub.status.problems"&&epubEditor_){epubEditor_->Execute({{"action","epub.edit.layout"},{"problems",true}});return;}
        if(Id=="text.goToLine"&&IsEpubEditing()) {if(auto* Action=epubEditor_->SourceView()->findChild<QAction*>("text.goToLine"))Action->trigger();return;}
        if(Id=="text.goToLine"){RunViewCommand(Id);return;}
        if(Id=="status.wrap"&&text_){text_->setWordWrap(!text_->isWordWrapEnabled());emit ViewStateChanged();return;}
        if(Id=="status.play"&&animation_){animation_->Play(!animation_->Playing());return;}
        bool Accepted=false;
        if(Id=="status.page") {
            const auto State=reading_&&!reading_->isHidden()?reading_->State():QJsonObject{};
            const int Count=pdf_?pdf_->totalPageCount():State["pageCount"].toInt();if(Count<1)return;
            const auto Page=QInputDialog::getInt(this,tr("쪽 이동"),tr("쪽 번호"),(pdf_?pdf_->currentPage():State["page"].toInt())+1,1,Count,1,&Accepted);
            if(Accepted){if(pdf_)pdf_->goToPage(Page-1);else reading_->GoTo(Page-1);}
        } else if(Id=="status.zoom"&&(pdf_||image_)) {
            const auto Zoom=QInputDialog::getInt(this,tr("확대율"),tr("배율 (%)"),qRound(pdf_?pdf_->zoomLevel():image_->displayScalePercent()),10,800,10,&Accepted);
            if(Accepted){if(pdf_)pdf_->setZoomLevel(Zoom);else image_->setZoomLevel(Zoom);}
        }
        Focus();
    }
    QJsonObject DocumentViewPane::ViewState() const
    {
        auto* Input=InputWidget();
        QJsonObject State{{"viewId",viewId_},{"canUndo",CanUndo()},{"canRedo",CanRedo()},
            {"inputFocused",Input&&(Input->hasFocus()||Input->isAncestorOf(QApplication::focusWidget()))}};
        if (canvas_) {
            State["page"] = canvas_->sheet_.page_;
            State["pageCount"] = canvas_->sheet_.pages_;
            State["readOnly"] = true;
            State["width"] = canvas_->sheet_.original_.width();
            State["height"] = canvas_->sheet_.original_.height();
        }
        if(markdown_)State["markdown"]=markdown_->State();
        if(rst_)State["rst"]=rst_->State();
        if (text_) {
            State["encoding"] = encoding_; State["bom"] = bom_; State["language"] = text_->currentLanguage();
            State["readOnly"] = text_->isReadOnly(); State["lineCount"] = text_->lineCount();
            if (auto* Backend = static_cast<ScintillaQtDirectBackend*>(text_->Backend())) {
                const auto Position = Backend->Send(SCI_GETCURRENTPOS);
                State["line"] = int(Backend->Send(SCI_LINEFROMPOSITION, Position)) + 1;
                State["column"] = int(Backend->Send(SCI_GETCOLUMN, Position)) + 1;
            }
            State["eol"] = statusEol_;
        }
        if(pdf_){State["page"]=pdf_->currentPage();State["pageCount"]=pdf_->totalPageCount();State["formsSupported"]=false;State["searchCount"]=pdf_->totalSearchResultCount();State["searching"]=pdf_->IsSearching();}
        if(image_){State["filter"]=image_->DisplayFilter();State["width"]=image_->ContentSize().width();State["height"]=image_->ContentSize().height();State["rendering"]=image_->IsRendering();State["renderError"]=image_->RenderError();}
        if (image_) State["imageFormat"] = image_->imageFormatName();
        if (property("hc.compactPreview").toBool()) {
            if (pdf_) {
                State["sidebar"] = pdf_->sidebarPosition() != QPDFView::SidebarHidden;
                State["annotations"] = pdf_->AnnotationToolBarShown();
                State["fitted"] = pdf_->zoomMode() == QPDFView::FitWidth;
            }
            if (image_) State["fitted"] = image_->fitMode() == QImageView::FitToWindow;
            if (text_) {
                State["ruler"] = text_->isRulerVisible();
                State["findBar"] = text_->IsFindBarVisible();
            }
        }
        if(reading_&&!reading_->isHidden())State["reading"]=reading_->State();
        if(animation_)State["animationPlaying"]=animation_->Playing();
        if(epub_){
            const auto Epub=currentEpub()->ViewState();State["epub"]=Epub;State["readOnly"]=!IsEpubEditing();State["epubMode"]=IsEpubEditing()?"edit":"reader";State["epubEditor"]=epubEditor_?epubEditor_->Snapshot():QJsonObject{};
            State["closed"]=epub_->ViewState()["retired"].toBool() && (!epubEditor_ || epubEditor_->IsPreviewClosed());
            State["ready"]=CanEditEpub() || (currentEpub()->IsLoaded()&&Epub["status"]=="ready"&&!epubClosing_&&Epub["attached"].toBool());
            State["error"]=!CanEditEpub() && Epub["status"]=="error"?Epub["message"].toString():QString();
        }
        if (video_) {
            const auto Details = video_->State();
            for (auto It = Details.begin(); It != Details.end(); ++It) State[It.key()] = It.value();
        }
        if(sqlite_){State["readOnly"]=sqlite_->IsReadOnly();State["closed"]=false;State["error"]=sqlite_->Error();State["ready"]=sqlite_->IsReady();State["locked"]=sqlite_->IsLocked();}
        if(hwp_){
            State["readOnly"]=true;State["closed"]=hwp_->IsClosed();State["error"]=hwp_->Error();
            const auto* Document=hwp_->Document();
            if (Document) State["inputSha256"] = QString::fromStdString(Document->Snapshot().source_.inputSha256_);
            State["ready"]=Document&&Document->Snapshot().lifecycle_==DocumentLifecycle::Ready&&!hwp_->IsClosing();
            if (State["ready"].toBool() && !Document->OfficePosition().isEmpty())
                State["officePosition"] = Document->OfficePosition();
            if(Document&&Document->Snapshot().error_)State["error"]=QString::fromStdString(Document->Snapshot().error_->code_);
        }
        if (bookReader_) {
            State.insert(book::Book, bookReader_->Snapshot());
            if (pdf_) State["bookLayout"] = bookReader_->LayoutText();
            if (reading_) State["bookUpscale"] = reading_->QualityStatus().upscale_ != ImageUpscaleState::Off;
        }
        return State;
    }
    void DocumentViewPane::SetBookFullscreen(bool On)
    {
        if (bookReader_) bookReader_->SetFullscreen(On);
    }
    QJsonObject DocumentViewPane::Execute(const QJsonObject& Request)
    {
        const auto Action=Request["action"].toString();
        auto Error=[](const char* Code){return QJsonObject{{"error",Code}};};
        if (bookReader_ && Action == "escape") return {{"accepted", bookReader_->DismissEnd()}};
        if (Action == book::ConfigureAction || Action == book::AckAction) {
            if (!property("hc.documentTab").toBool()) return Error("book-tab-required");
            const auto Config = Request[book::Book].toObject();
            if (Action == book::AckAction) {
                if (bookReader_) bookReader_->Acknowledge(Config);
                return {{"accepted", true}};
            }
            const auto Kind = Config[book::Kind].toString();
            if (!book::Valid(Config) || (Kind == "epub" ? !epub_ || IsEpubEditing() :
                Kind == "pdf" ? !pdf_ : !reading_ || reading_->isHidden() || !reading_->Book()))
                return Error("book-format");
            if (!bookReader_) bookReader_ = new BookReader(this);
            return bookReader_->Configure(Config) ? QJsonObject{{"accepted", true}} : Error("book-binding");
        }
        if(epub_) {
            if(Action=="epub.edit.begin")return editEpub(Request["locator"].toString(),Request["chapter"].toInt(-1))?QJsonObject{{"accepted",true}}:Error("epub-edit-unavailable");
            if(Action=="epub.edit.source-visible" && epubEditor_){if(auto* Edit=Part<QAction>("epubEdit"))Edit->setChecked(Request["visible"].toBool(true));return {{"accepted",true}};}
            if(Action.startsWith("epub.edit."))return !IsEpubEditing()?Error("epub-reader-mode"):epubEditor_?epubEditor_->Execute(Request):Error("epub-edit-not-open");
            if (bookReader_ && Action == "epub.reader.previous" && bookReader_->DismissEnd()) return {{"accepted", true}};
            if (bookReader_ && Action == "epub.reader.next" && bookReader_->TurnEnd()) return {{"accepted", true}};
            if(Action.startsWith("epub.reader."))return currentEpub()->ReaderAction(Action.mid(12),Request["value"])
                ? QJsonObject{{"accepted",true}} : Error("epub-reader-not-ready");
            if(Action.startsWith("epub.settings.")) return currentEpub()->ChangeReadingSettings(Action.mid(14),Request["profile"].toObject(),Request["global"].toBool())
                ? QJsonObject{{"accepted",true}} : Error("epub-settings-not-ready");
            return Error("epub-read-only");
        }
        if (video_) return video_->Execute(Action) ? QJsonObject{{"accepted",true}} : Error("document-view-command-unsupported");
        if(sqlite_)return Error("document-view-command-unsupported");
        if(hwp_){
            if (Action == "office.step" && IsOfficeDocumentFormat(viewId_) && property("hc.compactPreview").toBool()) {
                const int Delta = Request["delta"].toInt();
                auto* Document = hwp_->Document();
                if (!Document || !Document->focusProxy() || hwp_->IsClosing() || Document->OfficePosition().isEmpty()
                    || (Delta != 1 && Delta != -1)) return Error("document-navigation-unavailable");
                QKeyEvent Key(QEvent::KeyPress, Delta > 0 ? Qt::Key_PageDown : Qt::Key_PageUp,
                    viewId_ == "xlsx" ? Qt::ControlModifier : Qt::NoModifier);
                QApplication::sendEvent(Document->focusProxy(), &Key);
                return {{"accepted",true}};
            }
            if(Action!="print")return Error("document-view-command-unsupported");
            if(IsBusy()||!ViewState()["ready"].toBool())return Error("document-not-ready");
            QTimer::singleShot(0,hwp_,&HwpOpenWindow::Print);return {{"accepted",true}};
        }
        if(reading_&&!reading_->isHidden()&&(Action=="image.rotate"||Action=="image.flip"||Action=="image.crop"||Action=="image.resize"||Action=="image.composite"))return Error("image-copy-edit-required");
        if(Action.startsWith("reading.")&&reading_){
            if(Action=="reading.mode"&&(image_->isModified()||image_->IsEditing()))return Error("image-save-before-reading");
            if(Action=="reading.animation"){reading_->ToggleAnimation();return {{"accepted",true}};}
            if(Action=="reading.mode"){auto* Mode=findChild<QComboBox*>("imageReadingMode");const auto Value=qBound(0,Request["mode"].toInt(),2);Mode->setCurrentIndex(Value);emit Mode->activated(Value);}
            else if(Action=="reading.page")reading_->GoTo(Request["page"].toInt(),Request["relative"].toDouble());
            else if(Action=="reading.next")reading_->Move(1,Request["onePage"].toBool());else if(Action=="reading.previous")reading_->Move(-1,Request["onePage"].toBool());
            else if(Action=="reading.rtl")reading_->SetRightToLeft(Request["enabled"].toBool());else if(Action=="reading.cover")reading_->SetCover(Request["enabled"].toBool());
            else if(Action=="reading.split")reading_->SetSplit(Request["enabled"].toBool());
            else if(Action=="reading.zoom")reading_->Zoom(Request["factor"].toDouble(1));else if(Action=="reading.volume")reading_->OpenVolume(Request["direction"].toInt(1));
            else if(Action=="reading.gap")reading_->SetGap(Request["value"].toInt());else if(Action=="reading.bookmark")reading_->Bookmark();else if(Action=="reading.openBookmark")reading_->OpenBookmark();else if(Action=="reading.private")reading_->SetPrivate(Request["enabled"].toBool());
            else if(Action=="reading.fit")reading_->SetFit(Request["mode"].toInt());else return Error("reading-command");return {{"accepted",true}};
        }
        if(text_&&text_->isReadOnly()&&(Action=="replaceText"||Action=="text.replaceAll"))return Error("document-edit-unavailable");
        if(Action=="replaceText"&&text_){auto Text=Request["text"].toString();if(eol_=="CRLF")Text.replace("\r\n","\n").replace("\n","\r\n");text_->ReplaceContent(Text);return {{"accepted",true}};}
        if(Action=="selectAll"&&pdf_){pdf_->SelectAllText();return {{"accepted",true}};}
        if(Action=="selectAll"&&text_){static_cast<ScintillaQtDirectBackend*>(text_->Backend())->Send(SCI_SELECTALL);return {{"accepted",true}};}
        if(markdown_&&!markdown_->SourceVisible() && (Action=="print"||Action=="printToPdf"||Action=="printPreview"))return Error("markdown-source-print-only");
        if(rst_&&!rst_->SourceVisible() && (Action=="print"||Action=="printToPdf"||Action=="printPreview"))return Error("rst-source-print-only");
        if(Action.startsWith("rst.")) {
            if(Action=="rst.zoomSet" && Request.contains("value"))return rst_ && rst_->Run(Action,Request["value"])?QJsonObject{{"accepted",true}}:Error("rst-command-unavailable");
            return RunViewCommand(Action)?QJsonObject{{"accepted",true}}:Error("rst-command-unavailable");
        }
        // 메뉴 줄에서 받은 검색어는 소스에서 찾는다. 미리보기만 보일 때는 결과를 볼 수 있게 나란히 연다.
        if (Action == "text.find" && Request["panelSearch"].toBool() && property("hc.documentTab").toBool()) {
            if (rst_ && !rst_->SourceVisible()) rst_->Run("rst.split");
            if (markdown_ && !markdown_->SourceVisible()) markdown_->Run("markdown.split");
        }
        if(Action=="text.find"&&rst_&&!rst_->SourceVisible()){rst_->Run("rst.find");return {{"accepted",true}};}
        if(Action.startsWith("markdown."))return RunViewCommand(Action)?QJsonObject{{"accepted",true}}:Error("markdown-command-unavailable");
        if(Action=="text.find"&&markdown_&&!markdown_->SourceVisible()){markdown_->Run("markdown.find");return {{"accepted",true}};}
        if(Action=="text.find"&&text_)text_->findText(Request["text"].toString(),Request["regex"].toBool(),Request["caseSensitive"].toBool(),Request["wholeWords"].toBool());
        else if(Action=="text.replaceAll"&&text_)text_->replaceAll(Request["text"].toString(),Request["replacement"].toString(),Request["regex"].toBool(),Request["caseSensitive"].toBool(),Request["wholeWords"].toBool());
        else if(Action=="text.encoding"&&text_) {
            QString Failure;
            if (!SetSaveEncoding(Request["encoding"].toString(), Request.contains("bom") ? Request["bom"].toBool() : bom_, &Failure)) return {{"error", Failure}};
        }
        else if(Action=="pdf.page"&&pdf_)pdf_->goToPage(Request["page"].toInt());
        else if (Action == "pdf.step" && pdf_ && property("hc.compactPreview").toBool()) {
            const int Delta = qBound(-120, Request["delta"].toInt(), 120);
            pdf_->goToPage(qBound(0, pdf_->currentPage() + Delta, pdf_->totalPageCount() - 1));
        }
        // D11: page, zoom and the scroll inside the page. The scroll waits for the layout of the new zoom.
        else if(Action=="pdf.position"&&pdf_){
            const auto Mode=Request["zoomMode"].toInt(-1);
            if(Mode>=QPDFView::FitWidth&&Mode<=QPDFView::CustomZoom){pdf_->setZoomMode(QPDFView::ZoomMode(Mode));if(Mode==QPDFView::CustomZoom&&Request["zoomLevel"].toDouble()>0)pdf_->setZoomLevel(Request["zoomLevel"].toDouble());}
            if(Request.contains("page"))pdf_->goToPage(Request["page"].toInt());
            if(Request.contains("x")||Request.contains("y"))QTimer::singleShot(0,pdf_,[View=QPointer<QPDFView>(pdf_),X=Request["x"].toInt(),Y=Request["y"].toInt()]{
                if(!View)return;if(auto* Area=View->findChild<QScrollArea*>()){Area->horizontalScrollBar()->setValue(X);Area->verticalScrollBar()->setValue(Y);}
            });
        }
        else if(Action=="pdf.search"&&pdf_)pdf_->searchText(Request["text"].toString());
        else if(Action=="pdf.rotate"&&pdf_)pdf_->RotateCurrentPage(static_cast<QPDFView::RotationAngle>(Request["angle"].toInt()));
        else if(Action=="pdf.annotate"&&pdf_){if(!pdf_->AddAnnotation(Request["page"].toInt(),Request["kind"].toString(),QRectF(Request["x"].toDouble(),Request["y"].toDouble(),Request["width"].toDouble(),Request["height"].toDouble()),Request["text"].toString()))return Error("document-pdf-annotation");}
        else if(Action=="image.fit"&&image_){if(reading_&&!reading_->isHidden())reading_->SetFit(Request["mode"].toInt());else image_->setFitMode(static_cast<QImageView::FitMode>(qBound(0,Request["mode"].toInt(),4)));}
        else if(Action=="image.filter"&&image_)qualityTarget()->SetQualityFilter(Request["filter"].toString());
        // {"adjustment": {"contrast": 20}}: the values not named keep their present value.
        else if(Action=="image.adjust"&&image_){
            auto Value=qualityTarget()->Adjustment().Json();const auto Changes=Request["adjustment"].toObject();
            for(auto It=Changes.begin();It!=Changes.end();++It)Value[It.key()]=It.value();
            qualityTarget()->SetAdjustment(ImageAdjustment::FromJson(Value));
        }
        else if(Action=="image.rotate"&&image_){if(Request["angle"].toInt()==90)image_->rotateClockwise();else if(Request["angle"].toInt()==-90)image_->rotateCounterClockwise();else return Error("document-image-rotation");}
        else if(Action=="image.flip"&&image_){if(Request["vertical"].toBool())image_->flipVertical();else image_->flipHorizontal();}
        else if(Action=="image.crop"&&image_){if(!image_->ApplyCrop(QRect(Request["x"].toInt(),Request["y"].toInt(),Request["width"].toInt(),Request["height"].toInt())))return Error("document-image-crop");}
        else if(Action=="image.resize"&&image_){if(!image_->ApplyResize(QSize(Request["width"].toInt(),Request["height"].toInt()),Request["filter"].toString("auto")))return Error("document-image-resize");}
        else if(Action=="image.exportQuality"&&image_)quality_=qBound(-1,Request["quality"].toInt(-1),100);
        else if(Action=="image.composite"&&image_){QImage Image;Image.loadFromData(QByteArray::fromBase64(Request["bytes"].toString().toLatin1()));if(!image_->ApplyComposite(Image,QRectF(Request["x"].toDouble(),Request["y"].toDouble(),Request["width"].toDouble(),Request["height"].toDouble()),Request["angle"].toDouble()))return Error("document-image-composite");}
        else if(Action=="printToPdf"&&view_){
            QTemporaryFile Artifact; if(!Artifact.open())return Error("document-print-artifact");
            const auto Path=Artifact.fileName();Artifact.close();
            QPrinter Printer(QPrinter::HighResolution);Printer.setOutputFormat(QPrinter::PdfFormat);Printer.setOutputFileName(Path);
            PrintManager Manager;QImageView Printed;
            if(reading_&&!reading_->isHidden()){const auto Image=reading_->CurrentImage();if(Image.isNull())return Error("image-page-not-ready");Printed.LoadContent(Image,reading_->CurrentName(),false);Manager.printView(&Printed,&Printer);}else Manager.printView(view_,&Printer);
            QFile File(Path);if(!File.open(QIODevice::ReadOnly))return Error("document-print-output");
            const auto Bytes=File.readAll();if(!Bytes.startsWith("%PDF-"))return Error("document-print-output");
            const auto Saved=SaveTextFile(Request["path"].toString(),Bytes,{},{});
            if(!Saved.HasValue())return Error(Saved.Failure().code_.c_str());
        }
        else if(Action=="print"&&view_){QTimer::singleShot(0,this,[this]{PrintManager Printer;QImageView Printed;if(reading_&&!reading_->isHidden()){if(reading_->CurrentImage().isNull())return;Printed.LoadContent(reading_->CurrentImage(),reading_->CurrentName(),false);Printer.showPrintDialog(&Printed,this);}else Printer.showPrintDialog(view_,this);});}
        else if(Action=="printPreview"&&view_)QTimer::singleShot(0,this,[this]{if(reading_&&!reading_->isHidden()){if(reading_->CurrentImage().isNull())return;QImageView Printed;Printed.LoadContent(reading_->CurrentImage(),reading_->CurrentName(),false);PrintManager Printer;Printer.showPreview(&Printed,this);}else view_->printPreview();});
        else return Error("document-view-command-unsupported");
        return {{"accepted",true}};
    }
}

namespace hc::document {
bool DocumentViewPane::FitsSearchPanel() const { return !text_ || (text_->SizeTier() == hc::text::Tier::Normal && text_->Parts().Empty()); }
QString DocumentViewPane::SearchText() const { return text_ ? text_->Content() : QString{}; }
std::function<QJsonArray()> DocumentViewPane::CaptureBookSearchSources(const QString& Document) const {
    if (epubEditor_ && epubEditor_->IsReady()) return epubEditor_->CaptureSearchSources(Document);
    const auto Bytes = epubBytes_;
    return [Bytes, Document] {
        epub::EditModel Model; if (!Model.Load(Bytes)) return QJsonArray{QJsonObject{{"error",Model.Error()}}};
        return EpubSourceEditor::BuildSearchSources(Model, {}, Document);
    };
}
bool DocumentViewPane::ApplySearchText(const QString& Expected, const QString& Replacement) {
    if (!text_ || text_->isReadOnly() || text_->Content() != Expected) return false;
    const auto Bytes = Replacement.toUtf8();
    auto* Backend = static_cast<ScintillaQtDirectBackend*>(text_->Backend());
    Backend->Send(SCI_BEGINUNDOACTION); Backend->Send(SCI_SETTARGETSTART, 0); Backend->Send(SCI_SETTARGETEND, Backend->documentLength());
    Backend->Send(SCI_REPLACETARGET, Bytes.size(), reinterpret_cast<qintptr>(Bytes.constData())); Backend->Send(SCI_ENDUNDOACTION);
    return true;
}
void DocumentViewPane::SelectSearchRange(qint64 Start, qint64 Length) {
    if (!text_) return;
    const auto Units = text_->characterCount();
    if (Start < 0 || Length < 0 || Start > Units || Length > Units - Start) return;
    if (markdown_) markdown_->Run("markdown.source");
    if (rst_ && !rst_->SourceVisible()) rst_->Run("rst.source");
    auto* Backend = static_cast<ScintillaQtDirectBackend*>(text_->Backend());
    // UTF-16 offsets of the search result; the document is never copied to convert them.
    const auto Begin = Backend->Send(SCI_POSITIONRELATIVECODEUNITS, 0, Start), End = Backend->Send(SCI_POSITIONRELATIVECODEUNITS, Begin, Length);
    Backend->Send(SCI_SETSEL, Begin, End); Backend->Send(SCI_SCROLLCARET); text_->setFocus();
}
QWidget* DocumentViewPane::InputWidget() const {if(video_)return video_;if(canvas_)return canvas_->Widget();if(sqlite_)return sqlite_->InputWidget();if(markdown_)return markdown_->InputWidget();if(rst_)return rst_->InputWidget();return IsEpubEditing()?static_cast<QWidget*>(epubEditor_):epub_?static_cast<QWidget*>(currentEpub()):hwp_?static_cast<QWidget*>(hwp_):reading_&&!reading_->isHidden()?static_cast<QWidget*>(reading_):text_?text_->Backend()->widget():view_;}
QJsonObject DocumentViewPane::CaptureSelection() const
{
    if (sqlite_) return {{"mime", "text/plain"}, {"text", sqlite_->SelectionText()}};
    if (pdf_) return pdf_->ClipboardContent();
    if(reading_&&!reading_->isHidden()){QByteArray Bytes;QBuffer B(&Bytes);if(!B.open(QIODevice::WriteOnly)||!reading_->CurrentImage().save(&B,"PNG"))return {};return {{"mime","image/png"},{"bytes",QString::fromLatin1(Bytes.toBase64())}};}
    if (image_) return image_->ClipboardContent();
    if (!text_) return {};
    auto* Backend = static_cast<ScintillaQtDirectBackend*>(text_->Backend());
    QJsonArray Ranges; QStringList Parts;
    const int Count = static_cast<int>(Backend->Send(SCI_GETSELECTIONS));
    for (int Index = 0; Index < Count; ++Index) {
        const auto Start = Backend->Send(SCI_GETSELECTIONNSTART, Index), End = Backend->Send(SCI_GETSELECTIONNEND, Index);
        const auto Virtual = qMin(Backend->Send(SCI_GETSELECTIONNCARETVIRTUALSPACE, Index), Backend->Send(SCI_GETSELECTIONNANCHORVIRTUALSPACE, Index));
        Ranges.append(QJsonObject{{"start", qint64(Start)}, {"end", qint64(End)}, {"virtual", int(Virtual)}});
        QByteArray Bytes(End - Start + 1, Qt::Uninitialized);
        Sci_TextRangeFull Range{}; Range.chrg.cpMin = Start; Range.chrg.cpMax = End; Range.lpstrText = Bytes.data();
        Backend->Send(SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<qintptr>(&Range));
        Bytes.truncate(End - Start);
        Parts.append(text_->Parts().Empty() ? QString::fromUtf8(Bytes) : QString::fromStdString(text_->Parts().Strip(Bytes.toStdString(), Start)));
    }
    return {{"mime", "text/plain"}, {"start", Backend->selectionStartPos()}, {"end", Backend->selectionEndPos()},
        {"ranges", Ranges}, {"text", Parts.join("\r\n")}};
}
void DocumentViewPane::ApplyClipboard(const QString& Mode, const QString& Text, const QJsonObject& Selection)
{
    if (!text_ || text_->isReadOnly() || (Mode != "cut" && Mode != "paste")) return;
    auto* Backend = static_cast<ScintillaQtDirectBackend*>(text_->Backend());
    auto Ranges = Selection["ranges"].toArray();
    if (Ranges.isEmpty()) Ranges.append(Selection);
    QList<QJsonObject> Ordered; for (const auto& Range : Ranges) Ordered.append(Range.toObject());
    std::sort(Ordered.begin(), Ordered.end(), [](const auto& A, const auto& B) { return A["start"].toInteger() < B["start"].toInteger(); });
    const auto Bytes = Mode == "paste" ? Text.toUtf8() : QByteArray{};
    if (Bytes.contains('\0')) return;
    qint64 Projected = Backend->documentLength(), PreviousEnd = -1;
    for (const auto& Range : Ordered) {
        const qint64 Start = Range["start"].toInteger(), End = Range["end"].toInteger();
        const int Virtual = qMax(0, Range["virtual"].toInt());
        if (Start < 0 || End < Start || End > Backend->documentLength() || Start < PreviousEnd) return;
        PreviousEnd = End; Projected += Bytes.size() + (Mode == "paste" ? Virtual : 0) - (End - Start);
    }
    if (!text_->CanGrowBy(Projected - Backend->documentLength())) return;
    Backend->Send(SCI_BEGINUNDOACTION);
    Backend->Send(SCI_CLEARSELECTIONS);
    for (int Index = 0; Index < Ordered.size(); ++Index) {
        const auto Range = Ordered[Index];
        Backend->Send(Index == 0 ? SCI_SETSELECTION : SCI_ADDSELECTION, Range["end"].toInteger(), Range["start"].toInteger());
    }
    // Back-to-front replacement keeps the snapshot's UTF-8 positions valid.
    for (qsizetype Index = Ordered.size() - 1; Index >= 0; --Index) {
        const auto Range = Ordered[Index]; const qint64 Start = Range["start"].toInteger();
        const auto Insert = QByteArray(Mode == "paste" ? qMax(0, Range["virtual"].toInt()) : 0, ' ') + Bytes;
        Backend->Send(SCI_SETTARGETSTART, Start); Backend->Send(SCI_SETTARGETEND, Range["end"].toInteger());
        Backend->Send(SCI_REPLACETARGET, Insert.size(), reinterpret_cast<qintptr>(Insert.constData()));
        Backend->Send(SCI_SETSELECTIONNCARET, Index, Start + Insert.size());
        Backend->Send(SCI_SETSELECTIONNANCHOR, Index, Start + Insert.size());
    }
    Backend->Send(SCI_ENDUNDOACTION);
}
}

namespace hc::document {void DocumentViewPane::Cancel(){if(canvas_)canvas_->Cancel();ShowLoadingPreview({});if(epub_){epubClosing_=true;epub_->RequestClose();if(epubEditor_)epubEditor_->RequestPreviewClose();}if(hwp_&&hwp_->Document())hwp_->Document()->Cancel();if(video_)video_->Cancel();if(sqlite_)sqlite_->Cancel();if(image_)image_->CancelWork();if(reading_)reading_->Cancel();if(animation_)animation_->Clear();}}

namespace hc::document {
DocumentViewPane::~DocumentViewPane(){
    delete std::exchange(bookReader_, nullptr);
    ReturnToolbar();
    delete canvas_; canvas_ = nullptr;
    if(reading_)reading_->Cancel();
    if(image_)image_->CancelWork();
    // QWidget deletes children after this derived vtable has gone away.
    // Their resource-close signals must not call a DocumentViewPane thunk.
    for(auto* Child:findChildren<QObject*>())QObject::disconnect(Child,nullptr,this,nullptr);
    QObject::disconnect(&fm::style::ThemeManager::instance(),nullptr,this,nullptr);
}
}
