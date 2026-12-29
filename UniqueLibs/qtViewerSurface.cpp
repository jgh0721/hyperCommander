#include "qtViewerSurface.hpp"
#include "document/officePosition.hpp"
#include "comic/comicStore.hpp"
#include "folderSize.hpp"
#include "remote/panelLocation.hpp"
#include <fmstyle/StylePaint.h>
#include "productFont.hpp"
#include <fmstyle/ThemeManager.h>
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include <QAction>
#include "qtViewerProvider.hpp"
#include <QBuffer>
#include <QElapsedTimer>
#include <QFontDatabase>
#include <QLabel>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QPointer>
#include <QPlainTextEdit>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTextBrowser>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QDir>
#include <QJsonArray>
#include <QSet>
#include <qt_windows.h>
#include "qtMessageDialog.hpp"

using namespace hc::viewer;
namespace
{
    bool IsNetworkComic(const hc::storage::EntrySnapshot& Entry)
    {
        if (Entry.directory_ || !Entry.locator_.nesting_.empty()) return false;
        if (!hc::comic::MayHoldBook(QString::fromStdString(Entry.name_))) return false;
        return hc::folders::IsNetwork(Entry.locator_)
            || (Entry.locator_.kind_ == hc::storage::LocatorKind::Plugin && hc::remote::panel::IsRemote(Entry.locator_));
    }

    // QPlainTextEdit shapes an entire paragraph synchronously, even with
    // NoWrap. Keep normal documents unchanged and bound the visible window of
    // pathological paragraphs; search and whole-document copy use the source.
    class ViewerTextEdit final : public QPlainTextEdit
    {
    public:
        using QPlainTextEdit::QPlainTextEdit;
        static constexpr qsizetype PageSize = 32768;
        std::function<void()> pageChanged_;
        bool SetPagedSource(std::shared_ptr<const ViewerDocument> Source)
        {
            ClearSource();
            qsizetype Run = 0;
            for (auto Character : Source->text_)
            {
                Run = Character == u'\n' || Character == u'\r' || Character == 0x2029 ? 0 : Run + 1;
                if (Run > PageSize) {
                    source_ = std::move(Source); display_ = QString::fromStdU16String(source_->text_);
                    display_.replace("\r\n", "\n"); display_.replace('\r', '\n');
                    showPage(0); return true;
                }
            }
            return false;
        }
        void ClearSource() { source_.reset(); display_.clear(); offset_ = 0; }
        bool IsPaged() const { return static_cast<bool>(source_); }
        qsizetype Offset() const { return offset_; }
        qsizetype End() const { return offset_ + document()->characterCount() - 1; }
        qsizetype Size() const { return display_.size(); }
        void Page(bool Forward) { if (source_) showPage(Forward ? End() : std::max<qsizetype>(0, offset_ - PageSize)); }
        bool FindSource(const QString& Needle, bool Backward)
        {
            if (!source_) return false;
            const auto Text = QStringView(display_);
            const auto Cursor = textCursor();
            const auto From = offset_ + (Backward ? Cursor.selectionStart() : Cursor.selectionEnd());
            auto Found = Backward ? (From ? Text.lastIndexOf(Needle, From - 1, Qt::CaseInsensitive) : -1)
                : Text.indexOf(Needle, From, Qt::CaseInsensitive);
            if (Found < 0) Found = Backward ? Text.lastIndexOf(Needle, -1, Qt::CaseInsensitive) : Text.indexOf(Needle, 0, Qt::CaseInsensitive);
            if (Found < 0) return false;
            if (Found < offset_ || Found + Needle.size() > End()) showPage(Found);
            auto Selection = textCursor(); Selection.setPosition(static_cast<int>(Found - offset_));
            Selection.setPosition(static_cast<int>(Found - offset_ + Needle.size()), QTextCursor::KeepAnchor); setTextCursor(Selection);
            return true;
        }
    protected:
        QMimeData* createMimeDataFromSelection() const override
        {
            const auto Cursor = textCursor();
            if (source_ && Cursor.selectionStart() == 0 && Cursor.selectionEnd() == document()->characterCount() - 1)
            {
                auto* Data = new QMimeData; Data->setText(QString::fromStdU16String(source_->text_)); return Data;
            }
            return QPlainTextEdit::createMimeDataFromSelection();
        }
    private:
        void showPage(qsizetype Start)
        {
            if (!source_ || Start >= Size()) return;
            if (Start && display_[Start].isLowSurrogate()) --Start;
            offset_ = Start; auto Count = std::min(PageSize, Size() - Start);
            if (Start + Count < Size() && display_[Start + Count - 1].isHighSurrogate()) --Count;
            setPlainText(display_.mid(Start, Count));
            moveCursor(QTextCursor::Start); if (pageChanged_) pageChanged_();
        }
        std::shared_ptr<const ViewerDocument> source_;
        QString display_;
        qsizetype offset_ = 0;
    };
    class MarkdownDocument final : public QTextDocument
    {
    public:
        using QTextDocument::QTextDocument;
    protected:
        // An invalid QVariant asks Qt to try its fallback resource loaders.
        // A valid empty payload completes the request without filesystem I/O.
        QVariant loadResource(int, const QUrl&) override { return QByteArray{}; }
    };
    class MarkdownBrowser final : public QTextBrowser
    {
    public:
        explicit MarkdownBrowser(QWidget* Parent) : QTextBrowser(Parent) { setDocument(new MarkdownDocument(this)); }
    protected:
        // Markdown/HTML image URLs must never trigger filesystem or network I/O.
        QVariant loadResource(int, const QUrl&) override { return QByteArray{}; }
    };
    class ImageCanvas final : public QWidget
    {
    public:
        using QWidget::QWidget;
        void SetDocument(std::shared_ptr<const ViewerDocument> Document)
        {
            image_ = {}; document_ = std::move(Document);
            if (document_) image_ = QImage(reinterpret_cast<const uchar*>(document_->pixels_.data()),
                document_->width_, document_->height_, document_->width_ * 4, QImage::Format_RGBA8888);
            update();
        }
    protected:
        void paintEvent(QPaintEvent*) override
        {
            QPainter Painter(this); Painter.fillRect(rect(), palette().base());
            Painter.setRenderHint(QPainter::SmoothPixmapTransform);
            if (!image_.isNull()) Painter.drawImage(rect(), image_);
        }
    private:
        std::shared_ptr<const ViewerDocument> document_;
        QImage image_;
    };
}
struct QtViewerSurface::State
{
    ViewerService& service_;
    ViewerRequest request_;
    std::optional<ViewerOpenHandle> handle_;
    std::shared_ptr<const ViewerDocument> document_;
    QTimer* timer_ = nullptr;
    QLabel* status_ = nullptr;
    QStackedWidget* pages_ = nullptr;
    ViewerTextEdit* text_ = nullptr;
    QAction* previousPart_ = nullptr;
    QAction* nextPart_ = nullptr;
    MarkdownBrowser* markdown_ = nullptr;
    QScrollArea* imageScroll_ = nullptr;
    ImageCanvas* image_ = nullptr;
    QLineEdit* search_ = nullptr;
    QWidget* searchBar_ = nullptr;
    QAction* wrap_ = nullptr;
    QAction* source_ = nullptr;
    QAction* stop_ = nullptr;
    QAction* fit_ = nullptr;
    DocumentInfo info_;
    bool ready_ = false, inserting_ = false, fitImage_ = true;
    std::size_t inserted_ = 0;
    QTextCursor insertion_;
    double imageScale_ = 1;
    QtPluginViewerSurface* pluginViewer_ = nullptr;
    QMenu* pluginMenu_ = nullptr;
    QMenu* options_ = nullptr;
    ViewerChoices pluginChoices_;
    ViewerSelection pluginSelection_;
    std::vector<PluginViewerChoice> automaticChoices_;
    std::vector<PluginViewerChoice> previewChoices_;
    bool automaticPlugin_ = false;
    mutable bool previewPinned_ = false;
    bool closeApproved_ = false, resumed_ = false;
    // 선택 따라가기가 문서를 닫아도 되는지 기다린다. 그사이에 닫기를 고르면 다시 열지 않고 닫는다.
    bool resuming_ = false, leaving_ = false;
    std::optional<PluginViewerChoice> selectedPlugin_;
    // 창을 닫기 전에 보낸 요청의 번호와, 보관하는 문서의 세션.
    std::uint64_t exit_ = 0, retire_ = 0, check_ = 0;
    QString exitSession_;
    std::vector<QAction*> builtinActions_;
    QToolBar* toolbar_ = nullptr;
    QTimer* slow_ = nullptr;
    QTimer* notice_ = nullptr;
    bool failed_ = false, bare_ = false;
    explicit State(ViewerService& Service) : service_(Service) {}
    // 내장 뷰어의 빠른 보기에는 뷰어의 메뉴와 도구가 있고, 이름과 고침 표시는 패널의 탭과 도구 줄이 보인다.
    bool Quiet() const
    {
        return !failed_ && request_.purpose_ == ViewerPurpose::QuickPreview && pluginViewer_ && pages_->currentWidget() == pluginViewer_
            && selectedPlugin_ && selectedPlugin_->id_ == "builtin.hyperviewer";
    }
    // 이 줄이 할 일이 없으면 접어 문서에 자리를 준다. 여는 데 오래 걸리거나 알릴 것이 있으면 상태 글이 나온다.
    void SyncChrome()
    {
        const bool Hidden = bare_ || Quiet();
        toolbar_->setVisible(!Hidden);
        if (bare_) { slow_->stop(); status_->hide(); }
        else if (!Hidden || notice_->isActive()) { slow_->stop(); status_->show(); }
        else if (ready_) { slow_->stop(); status_->hide(); }
        else if (!slow_->isActive()) slow_->start();
        auto* Layout = toolbar_->parentWidget()->layout();
        const int Edge = Hidden ? 0 : 4;
        Layout->setContentsMargins(Edge, Edge, Edge, Edge); Layout->setSpacing(Edge);
    }
    void SetStatus(const QString& Text) { if (!notice_->isActive()) status_->setText(Text); }
    // 문서를 보는 중에도 읽어야 하는 글. 잠시 보인 뒤 접는다.
    void Notice(const QString& Text) { status_->setText(Text); notice_->start(); SyncChrome(); }
};
QtViewerSurface::QtViewerSurface(ViewerService& Service, QWidget* Parent)
    : QWidget(Parent), state_(std::make_unique<State>(Service))
{
    auto& S = *state_; setObjectName("hc.viewer.surface"); setMinimumSize(240, 180);
    auto* Layout = new QVBoxLayout(this); Layout->setContentsMargins(4, 4, 4, 4); Layout->setSpacing(4);
    auto* Toolbar = new QToolBar(this); Toolbar->setObjectName("hc.viewer.toolbar"); Toolbar->setIconSize(QSize(20, 20)); Layout->addWidget(Toolbar);
    S.toolbar_ = Toolbar;
    S.slow_ = new QTimer(this); S.slow_->setSingleShot(true); S.slow_->setInterval(400);
    connect(S.slow_, &QTimer::timeout, this, [this] { if (!state_->ready_) state_->status_->show(); });
    S.notice_ = new QTimer(this); S.notice_->setSingleShot(true); S.notice_->setInterval(8000);
    connect(S.notice_, &QTimer::timeout, this, [this] { state_->SyncChrome(); });
    const auto Action = [&](const QString& Text, const QString& Command) {
        auto* Value = Toolbar->addAction(Text); Value->setObjectName("hc.viewer." + Command);
        Value->setShortcut(hc::defaults::ViewerSurfaceShortcut<QKeySequence>(Command)); Value->setShortcutContext(Qt::WidgetWithChildrenShortcut); addAction(Value);
        connect(Value, &QAction::triggered, this, [this, Command] { Execute(Command); }); return Value;
    };
    Action(tr("찾기"), "find");
    Action(tr("−"), "zoom-out")->setToolTip(tr("축소"));
    Action(tr("+"), "zoom-in")->setToolTip(tr("확대"));
    S.fit_ = Action(tr("맞춤"), "fit");
    S.stop_ = Action(tr("중지"), "cancel");
    S.previousPart_ = Action(tr("이전 구간"), "previous-part"); S.previousPart_->setVisible(false);
    S.nextPart_ = Action(tr("다음 구간"), "next-part"); S.nextPart_->setVisible(false);
    auto* Options = Toolbar->addAction(tr("보기")); Options->setObjectName("hc.viewer.options");
    auto* Menu = new QMenu(Toolbar); Options->setMenu(Menu); S.options_ = Menu;
    if (auto* Button = qobject_cast<QToolButton*>(Toolbar->widgetForAction(Options))) Button->setPopupMode(QToolButton::InstantPopup);
    S.wrap_ = Menu->addAction(tr("자동 줄 바꿈")); S.wrap_->setCheckable(true); S.wrap_->setObjectName("hc.viewer.wrap");
    S.source_ = Menu->addAction(tr("Markdown 원문")); S.source_->setCheckable(true); S.source_->setObjectName("hc.viewer.source");
    auto* Original = Menu->addAction(tr("이미지 원본 크기")); connect(Original, &QAction::triggered, this, [this] { Execute("original-size"); });
    auto* Fallback = Menu->addAction(tr("텍스트로 다시 열기")); Fallback->setObjectName("hc.viewer.fallback");
    connect(Fallback, &QAction::triggered, this, [this] { state_->request_.provider_ = "builtin.text"; reopen(); });
    auto* Encoding = Menu->addMenu(tr("텍스트 인코딩"));
    for (const auto& Name : {"auto", "utf-8", "utf-16le", "utf-16be", "utf-32le", "utf-32be", "cp949", "system"})
    {
        auto* Value = Encoding->addAction(QString::fromLatin1(Name)); Value->setObjectName("hc.viewer.encoding." + QString::fromLatin1(Name));
        connect(Value, &QAction::triggered, this, [this, Name] { state_->request_.encoding_ = Name; state_->request_.provider_ = "builtin.text"; reopen(); });
    }
    S.searchBar_ = new QWidget(this); auto* SearchLayout = new QHBoxLayout(S.searchBar_); SearchLayout->setContentsMargins(0, 0, 0, 0);
    S.search_ = new QLineEdit(S.searchBar_); S.search_->setObjectName("hc.viewer.search"); S.search_->setPlaceholderText(tr("찾을 내용")); S.search_->setAccessibleName(tr("찾을 내용"));
    SearchLayout->addWidget(S.search_);
    for (const bool Backward : {true, false})
    {
        auto* Button = new QToolButton(S.searchBar_); Button->setText(Backward ? tr("이전") : tr("다음"));
        SearchLayout->addWidget(Button); connect(Button, &QToolButton::clicked, this, [this, Backward] { find(Backward); });
    }
    S.search_->installEventFilter(this); connect(S.search_, &QLineEdit::returnPressed, this, [this] { find(false); });
    Layout->addWidget(S.searchBar_); S.searchBar_->hide();
    S.status_ = new QLabel(tr("파일을 선택하십시오."), this); S.status_->setObjectName("hc.viewer.status"); S.status_->setTextFormat(Qt::PlainText); S.status_->setWordWrap(true); Layout->addWidget(S.status_);
    S.pages_ = new QStackedWidget(this); Layout->addWidget(S.pages_, 1);
    S.text_ = new ViewerTextEdit(S.pages_); S.text_->setObjectName("hc.viewer.text"); S.text_->setReadOnly(true); S.text_->setUndoRedoEnabled(false); S.text_->setLineWrapMode(QPlainTextEdit::NoWrap);
    S.text_->pageChanged_ = [this] {
        auto& S = *state_; S.previousPart_->setEnabled(S.text_->Offset() > 0); S.nextPart_->setEnabled(S.text_->End() < S.text_->Size());
        if (S.ready_) S.status_->setText(tr("긴 본문 · 문자 %1–%2 / %3 · 전체 선택 후 복사는 원문 전체에 적용됩니다.")
            .arg(S.text_->Offset() + 1).arg(S.text_->End()).arg(S.text_->Size()));
    };
    fm::style::bindMonoFont(S.text_);
    S.markdown_ = new MarkdownBrowser(S.pages_); S.markdown_->setObjectName("hc.viewer.markdown"); S.markdown_->setOpenLinks(false); S.markdown_->setOpenExternalLinks(false);
    const auto RefreshProse = [Markdown = S.markdown_] { Markdown->setFont(hc::theme::ScaledDialogFont(16.0 / 15)); };
    RefreshProse();
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, S.markdown_, RefreshProse);
    connect(S.markdown_, &QTextBrowser::anchorClicked, this, [this](const QUrl& Url) {
        if (Url.isRelative() && Url.path().isEmpty() && !Url.fragment().isEmpty()) state_->markdown_->scrollToAnchor(Url.fragment());
        else if (Url.isValid() && (Url.scheme() == "https" || Url.scheme() == "http") && !Url.host().isEmpty()) emit LinkRequested(Url);
        else state_->Notice(tr("이 링크 형식은 열 수 없습니다."));
    });
    S.imageScroll_ = new QScrollArea(S.pages_); S.imageScroll_->setObjectName("hc.viewer.image"); S.imageScroll_->setAlignment(Qt::AlignCenter);
    S.image_ = new ImageCanvas; S.imageScroll_->setWidget(S.image_); S.imageScroll_->viewport()->installEventFilter(this);
    S.pages_->addWidget(S.text_); S.pages_->addWidget(S.markdown_); S.pages_->addWidget(S.imageScroll_);
    connect(S.wrap_, &QAction::toggled, this, [this](bool On) { state_->text_->setLineWrapMode(On ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap); });
    connect(S.source_, &QAction::toggled, this, [this] { if (state_->document_) present(); });
    S.timer_ = new QTimer(this); S.timer_->setInterval(16); connect(S.timer_, &QTimer::timeout, this, &QtViewerSurface::poll);
    S.builtinActions_ = {findChild<QAction*>("hc.viewer.find"), findChild<QAction*>("hc.viewer.zoom-out"),
        findChild<QAction*>("hc.viewer.zoom-in"), S.wrap_, S.source_, Original};
    S.pluginMenu_ = Menu->addMenu(tr("플러그인으로 열기")); S.pluginMenu_->setObjectName("hc.viewer.plugins");
    S.pluginMenu_->menuAction()->setVisible(false);
    connect(S.pluginMenu_, &QMenu::aboutToShow, this, &QtViewerSurface::refreshPluginMenu);
    setFocusProxy(S.text_); S.fit_->setEnabled(false); S.stop_->setEnabled(false);
}
QtViewerSurface::~QtViewerSurface() { Close(); }
void QtViewerSurface::ConfigurePlugins(QtPluginViewerController* Controller, ViewerChoices Choices, ViewerSelection Selection)
{
    auto& S = *state_; if (S.pluginViewer_) return;
    S.pluginChoices_ = std::move(Choices); S.pluginViewer_ = new QtPluginViewerSurface(Controller, S.pages_); S.pages_->addWidget(S.pluginViewer_);
    S.pluginSelection_ = std::move(Selection);
    connect(S.pluginViewer_, &QtPluginViewerSurface::ReturnFocusRequested, this, &QtViewerSurface::ReturnFocusRequested);
    connect(S.pluginViewer_, &QtPluginViewerSurface::DocumentViewChanged, this, [this] {
        const auto Info = CurrentDocument();
        if (state_->info_ == Info) return;
        state_->info_ = Info;
        emit DocumentInfoChanged();
    });
    connect(S.pluginViewer_, &QtPluginViewerSurface::FullscreenRequested, this, &QtViewerSurface::FullscreenRequested);
    connect(S.pluginViewer_, &QtPluginViewerSurface::ActivityChanged, this, &QtViewerSurface::ActivityChanged);
    S.pluginMenu_->menuAction()->setVisible(true);
    connect(S.pluginViewer_, &QtPluginViewerSurface::Ready, this, [this](const QString& Id) {
        auto& S = *state_; if ((!S.selectedPlugin_ && !S.automaticPlugin_) || QString::fromStdString(S.pluginViewer_->Snapshot().id_) != Id) return;
        if (S.automaticPlugin_)
        {
            const auto Selected = S.pluginViewer_->Details().selectedCandidate_;
            if (!Selected || *Selected >= S.automaticChoices_.size()) { fail("viewer-selection-invalid"); return; }
            S.selectedPlugin_ = S.automaticChoices_[*Selected];
        }
        S.ready_ = true; S.stop_->setEnabled(false);
        if (auto* Find = findChild<QAction*>("hc.viewer.find")) Find->setEnabled(S.pluginViewer_->CanSearch());
        const auto Details = S.pluginViewer_->Details();
        auto Status = tr("%1 · %2").arg(QString::fromStdString(S.pluginViewer_->Snapshot().source_.name_), S.selectedPlugin_->name_);
        if (!Details.documentChannel_) Status += Details.directOriginal_
            ? tr(" · 원본 직접 저장 · 충돌 처리는 플러그인 담당") : tr(" · 읽기 전용 복사본");
        S.SetStatus(Status); S.failed_ = false; S.SyncChrome();
        if (S.previewPinned_ && hasFocus()) S.pluginViewer_->EnterPreview();
        S.info_ = CurrentDocument();
        QPointer<QtViewerSurface> Guard(this);
        emit Ready(Id);
        if (Guard && state_->ready_) emit DocumentInfoChanged();
    });
    connect(S.pluginViewer_, &QtPluginViewerSurface::Failed, this, [this](const QString& Code) {
        auto& S = *state_;
        if (S.request_.purpose_ == ViewerPurpose::QuickPreview && !S.ready_ && S.selectedPlugin_
            && S.selectedPlugin_->id_ == "builtin.hyperviewer" && S.request_.provider_ != "wlx"
            && QtPluginViewerSurface::IsFormatRejection(Code)) {
            if (S.request_.provider_ == "preview-builtin" && S.previewChoices_.size() > 1) {
                S.request_.provider_ = "preview-plugins"; reopen(); return;
            }
            fail("viewer-no-match"); return;
        }
        if (S.selectedPlugin_ || S.automaticPlugin_) fail(Code);
    });
    connect(S.pluginViewer_, &QtPluginViewerSurface::NoMatch, this, [this] {
        if (!state_->automaticPlugin_) return;
        if (state_->request_.purpose_ == ViewerPurpose::QuickPreview) {
            auto& S = *state_;
            if (S.request_.provider_ != "preview-plugins" && !S.previewChoices_.empty()
                && S.previewChoices_.front().id_ == "builtin.hyperviewer") {
                S.request_.provider_ = "preview-last"; reopen(); return;
            }
            fail("viewer-no-match"); return;
        }
        state_->request_.provider_.clear(); reopen();
    });
    connect(S.pluginViewer_, &QtPluginViewerSurface::CloseRequested, this, [this] {
        const auto Details = state_->pluginViewer_->Details();
        if (Details.externalArchive_ && !Details.externalArchiveDone_) { RequestClose(); return; }
        state_->closeApproved_ = true;
        emit CloseRequested();
    });
}
std::vector<QtViewerSurface::PluginViewerChoice> QtViewerSurface::currentPreviewChoices() const
{
    auto Choices = state_->previewChoices_;
    if (!state_->pluginChoices_) return Choices;
    const auto Current = state_->pluginChoices_();
    for (auto& Choice : Choices) {
        if (Choice.id_ == "builtin.hyperviewer") continue;
        const auto It = std::find_if(Current.begin(), Current.end(), [&](const auto& Item) {
            return Item.options_.binaryPath_.compare(Choice.options_.binaryPath_, Qt::CaseInsensitive) == 0;
        });
        if (It == Current.end()) Choice.options_.approval_.approved_ = false;
        else {
            const auto Writer = Choice.options_.writer_;
            Choice.options_ = It->options_; Choice.options_.writer_ = Writer;
        }
    }
    return Choices;
}
void QtViewerSurface::refreshPluginMenu()
{
    auto& S = *state_; S.pluginMenu_->clear();
    for (const bool Force : {false, true})
    {
        auto* Action = S.pluginMenu_->addAction(Force ? tr("플러그인 우선으로 자동 선택") : tr("자동 선택"));
        Action->setObjectName(Force ? "hc.viewer.plugin.force" : "hc.viewer.plugin.automatic");
        Action->setEnabled(static_cast<bool>(S.request_.source_) && !IsPinned());
        connect(Action, &QAction::triggered, this, [this, Force] {
            if (IsPinned()) return;
            state_->request_.provider_ = Force ? "wlx-force" : "wlx-auto"; reopen();
        });
    }
    S.pluginMenu_->addSeparator();
    const auto Choices = S.request_.purpose_ == ViewerPurpose::QuickPreview ? currentPreviewChoices()
        : S.pluginChoices_ ? S.pluginChoices_() : std::vector<PluginViewerChoice>{};
    for (const auto& Choice : Choices)
    {
        auto* Action = S.pluginMenu_->addAction(Choice.name_); Action->setObjectName("hc.viewer.plugin." + Choice.id_);
        Action->setEnabled(static_cast<bool>(S.request_.source_) && !IsPinned());
        connect(Action, &QAction::triggered, this, [this, Id = Choice.id_] {
            if (IsPinned()) return;
            // Re-read approval when executing: the menu may predate revocation.
            const auto Current = state_->request_.purpose_ == ViewerPurpose::QuickPreview ? currentPreviewChoices()
                : state_->pluginChoices_();
            const auto It = std::find_if(Current.begin(), Current.end(), [&](const auto& Item) { return Item.id_ == Id; });
            if (It == Current.end())
            {
                auto Request = state_->request_; Close(); state_->request_ = std::move(Request);
                fail("viewer-plugin-unavailable"); return;
            }
            state_->selectedPlugin_ = *It; state_->request_.provider_ = "wlx"; reopen();
        });
    }
    if (Choices.empty()) S.pluginMenu_->addAction(tr("호스트 사용으로 설정된 플러그인이 없습니다."))->setEnabled(false);
    if (S.pluginViewer_) {
        const auto Details = S.pluginViewer_->Details();
        if (Details.host_.running_ && !Details.idle_) {
            S.pluginMenu_->addSeparator();
            auto* Stop = S.pluginMenu_->addAction(tr("플러그인 강제 종료…")); Stop->setObjectName("hc.viewer.plugin.forceStop");
            connect(Stop, &QAction::triggered, this, [this] { state_->pluginViewer_->Execute("force-stop"); });
        }
    }
}
void QtViewerSurface::Open(std::shared_ptr<hc::storage::IContentSource> Source, ViewerPurpose Purpose)
{
    if (IsPinned()) return;
    state_->request_ = ViewerRequest{}; state_->request_.source_ = std::move(Source); state_->request_.purpose_ = Purpose;
    const auto Mode = state_->pluginSelection_ ? state_->pluginSelection_() : PluginViewerSelectionMode::Manual;
    if (state_->pluginViewer_ && Mode != PluginViewerSelectionMode::Manual)
        state_->request_.provider_ = Mode == PluginViewerSelectionMode::Force ? "wlx-force" : "wlx-auto";
    reopen();
}
void QtViewerSurface::reopen()
{
    auto& S = *state_;
    // Entering the preview while it loads pins the file, not the failed
    // candidate. Only continue the same initial request, never a live editor.
    const bool Pinned = IsPinned();
    if (Pinned && (S.ready_ || (S.request_.provider_ != "preview-plugins" && S.request_.provider_ != "preview-last"))) return;
    auto Request = S.request_; auto SelectedPlugin = S.selectedPlugin_;
    Close(); S.request_ = std::move(Request); S.previewPinned_ = Pinned; S.failed_ = false;
    const bool Preview = S.request_.purpose_ == ViewerPurpose::QuickPreview;
    const bool Builtin = Preview && (S.request_.provider_ == "preview-builtin" || S.request_.provider_ == "preview-last");
    if (S.pluginViewer_ && (S.request_.provider_ == "wlx-auto" || S.request_.provider_ == "wlx-force" || S.request_.provider_ == "preview-plugins"))
    {
        S.automaticPlugin_ = true;
        // Capture names and options together; later settings edits must not
        // change the identity associated with the selected candidate index.
        S.automaticChoices_ = S.request_.purpose_ == ViewerPurpose::QuickPreview ? currentPreviewChoices()
            : S.pluginChoices_ ? S.pluginChoices_() : std::vector<PluginViewerChoice>{};
        // A built-in document can still reject the format asynchronously.
        // Keep it in its own step, including when a warm helper is reused.
        if (Preview) std::erase_if(S.automaticChoices_, [](const auto& Choice) { return Choice.id_ == "builtin.hyperviewer"; });
        std::vector<hc::plugins::PluginViewerOptions> Candidates;
        for (const auto& Choice : S.automaticChoices_)
        { auto Options = Choice.options_; Options.purpose_ = S.request_.purpose_; Candidates.push_back(std::move(Options)); }
        hc::plugins::PluginViewerSelectionPolicy Policy; Policy.force_ = S.request_.provider_ == "wlx-force";
        if (!Preview || (S.request_.provider_ == "wlx-auto" && !S.previewChoices_.empty()
            && S.previewChoices_.front().id_ == "builtin.hyperviewer")) Policy.builtinProbe_ = CanViewBuiltinMultimedia;
        S.pages_->setCurrentWidget(S.pluginViewer_); setFocusProxy(S.pluginViewer_); S.searchBar_->hide();
        for (auto* Action : S.builtinActions_) Action->setEnabled(false);
        S.status_->setText(tr("뷰어를 자동 선택하는 중…")); S.stop_->setEnabled(true); S.SyncChrome();
        S.pluginViewer_->OpenAutomatic(std::move(Candidates), S.request_.source_, std::move(Policy)); return;
    }
    if (Builtin) SelectedPlugin = S.previewChoices_.front();
    if ((Builtin || S.request_.provider_ == "wlx") && SelectedPlugin && S.pluginViewer_)
    {
        S.selectedPlugin_ = std::move(SelectedPlugin); S.pages_->setCurrentWidget(S.pluginViewer_); setFocusProxy(S.pluginViewer_);
        S.searchBar_->hide(); for (auto* Action : S.builtinActions_) Action->setEnabled(false);
        S.status_->setText(tr("플러그인으로 여는 중…")); S.stop_->setEnabled(true); S.SyncChrome();
        auto Options = S.selectedPlugin_->options_; Options.purpose_ = S.request_.purpose_;
        S.pluginViewer_->Open(std::move(Options), S.request_.source_); return;
    }
    for (auto* Action : S.builtinActions_) Action->setEnabled(true);
    S.pages_->setCurrentWidget(S.text_); setFocusProxy(S.text_);
    S.status_->setText(tr("파일을 읽는 중…")); S.SyncChrome();
    auto Opened = S.service_.Open(S.request_);
    if (!Opened.HasValue()) { fail(QString::fromStdString(Opened.Failure().code_)); return; }
    S.handle_ = std::move(Opened.Value()); S.stop_->setEnabled(true); S.timer_->start();
}
void QtViewerSurface::OpenPreview(std::shared_ptr<hc::storage::IContentSource> Source, std::vector<PluginViewerChoice> Choices,
    PreviewMode Display)
{
    if (IsPinned()) return;
    for (auto& Choice : Choices)
        Choice.options_.compactPreview_ = Display == PreviewMode::Compact && Choice.id_ == "builtin.hyperviewer";
    const auto Mode = state_->pluginSelection_ ? state_->pluginSelection_() : PluginViewerSelectionMode::Manual;
    // 외부 플러그인이 형식을 확인하려고 네트워크 원본 전체를 복사할 수 있다.
    // 내장 뷰어가 먼저 열고, 형식을 거부하면 기존 플러그인 순서로 이어 간다.
    const bool BuiltinFirst = !Choices.empty() && Choices.front().id_ == "builtin.hyperviewer"
        && (Mode == PluginViewerSelectionMode::Manual || Choices.size() == 1
            || (Mode == PluginViewerSelectionMode::Automatic && Source && IsNetworkComic(Source->Describe())));
    // A following preview keeps its own helper; replace only its clean document.
    // Full-view windows never enter this path.
    if (BuiltinFirst && state_->request_.purpose_ == ViewerPurpose::QuickPreview && state_->pluginViewer_
        && state_->selectedPlugin_ && state_->selectedPlugin_->id_ == "builtin.hyperviewer"
        && Choices.front().options_.approval_.approved_
        && Choices.front().options_.approval_.reviewed_ == state_->selectedPlugin_->options_.approval_.reviewed_
        && Choices.front().options_.binaryPath_ == state_->selectedPlugin_->options_.binaryPath_
        && state_->pluginViewer_->ReusePreview(Choices.front().options_, Source)) {
        state_->request_.source_ = std::move(Source); state_->ready_ = false;
        state_->request_.provider_ = "preview-builtin";
        state_->selectedPlugin_ = Choices.front(); state_->previewChoices_ = std::move(Choices);
        forgetSession();
        state_->SetStatus(tr("파일을 읽는 중…")); state_->SyncChrome(); return;
    }
    state_->previewChoices_ = std::move(Choices);
    state_->request_ = ViewerRequest{};
    state_->request_.source_ = std::move(Source);
    state_->request_.purpose_ = ViewerPurpose::QuickPreview;
    state_->request_.provider_ = BuiltinFirst ? "preview-builtin" : Mode == PluginViewerSelectionMode::Force ? "wlx-force" : "wlx-auto";
    reopen();
    forgetSession();
}
// 보관본은 한 번만 연다. 같은 파일을 다른 방식으로 다시 열 때 이미 쓰는 세션을 또 요구하지 않게 한다.
void QtViewerSurface::forgetSession()
{
    state_->resumed_ = std::ranges::any_of(state_->previewChoices_, [](const auto& Choice) { return !Choice.options_.sessionId_.isEmpty(); });
    for (auto& Choice : state_->previewChoices_) Choice.options_.sessionId_.clear();
    if (state_->selectedPlugin_) state_->selectedPlugin_->options_.sessionId_.clear();
}
void QtViewerSurface::Close()
{
    auto& S = *state_; S.timer_->stop(); S.ready_ = false;
    S.previewPinned_ = false; S.closeApproved_ = false;
    S.text_->ClearSource(); S.previousPart_->setVisible(false); S.nextPart_->setVisible(false);
    if (S.pluginViewer_) S.pluginViewer_->Close(); S.selectedPlugin_.reset();
    S.automaticPlugin_ = false; S.automaticChoices_.clear();
    S.text_->document()->setLayoutEnabled(false);
    if (S.inserting_) S.insertion_.endEditBlock();
    S.inserting_ = false; S.insertion_ = QTextCursor{};
    if (S.handle_) S.handle_->session_->Close(); S.handle_.reset(); S.document_.reset(); S.request_.source_.reset();
    S.text_->document()->setLayoutEnabled(false); S.text_->clear(); S.text_->document()->setLayoutEnabled(true);
    S.markdown_->clear(); S.image_->SetDocument({}); S.stop_->setEnabled(false); S.fit_->setEnabled(false);
    S.slow_->stop(); S.notice_->stop();
    S.status_->setText(tr("뷰어를 닫았습니다."));
}
bool QtViewerSurface::WasInteracted() const { return state_->pluginViewer_ && state_->pluginViewer_->WasInteracted(); }
bool QtViewerSurface::IsPinned() const
{
    auto& S = *state_;
    if (S.request_.purpose_ != ViewerPurpose::QuickPreview || !S.pluginViewer_) return false;
    const auto Details = S.pluginViewer_->Details();
    // WLX cannot report unsaved edits. Following selection allows replacement even after Tab or a click.
    if (S.selectedPlugin_ && S.selectedPlugin_->options_.followSelection_ && !Details.documentChannel_) return false;
    if ((!Details.documentChannel_ && S.pluginViewer_->WasInteracted()) || Details.directOriginal_ || Details.externalArchive_) S.previewPinned_ = true;
    if (Details.documentChannel_) {
        for (const auto& Item : Details.documentState_["documents"].toArray()) {
            const auto Record = Item.toObject();
            if (Record["dirty"].toBool() || Record["saving"].toBool() || Record["archivePending"].toBool() || Record["archiveUpdating"].toBool()) S.previewPinned_ = true;
        }
    }
    if (S.previewPinned_ && S.ready_) S.SetStatus(tr("편집 보호를 위해 현재 파일 유지 · 닫을 때 변경 내용을 확인합니다."));
    return S.previewPinned_;
}
void QtViewerSurface::EnterPreview()
{
    if (state_->request_.purpose_ == ViewerPurpose::QuickPreview && state_->pluginViewer_)
        state_->pluginViewer_->EnterPreview();
}
void QtViewerSurface::Pin()
{
    if (state_->request_.purpose_ != ViewerPurpose::QuickPreview) return;
    state_->previewPinned_ = true;
    EnterPreview();
}
bool QtViewerSurface::CanUnpin() const
{
    const auto& S = *state_;
    if (S.request_.purpose_ != ViewerPurpose::QuickPreview) return false;
    if (!S.ready_ || !S.pluginViewer_) return false;
    const auto Details = S.pluginViewer_->Details();
    // Only the built-in viewer tells whether something was edited.
    if (!Details.documentChannel_ || Details.directOriginal_ || Details.externalArchive_) return false;
    for (const auto& Item : Details.documentState_["documents"].toArray()) {
        const auto Record = Item.toObject();
        if (Record["dirty"].toBool() || Record["saving"].toBool() || Record["archivePending"].toBool() || Record["archiveUpdating"].toBool()) return false;
    }
    return true;
}
std::optional<hc::ui::UnsavedDocument> QtViewerSurface::Unsaved() const
{
    const auto& S = *state_;
    const auto Record = activeDocument();
    if (S.request_.purpose_ != ViewerPurpose::QuickPreview || !S.request_.source_ || !Record["dirty"].toBool()
        || !Record["parkable"].toBool() || Record["sessionId"].toString().isEmpty() || Record["documentId"].toString().isEmpty()) return {};
    const auto Details = S.pluginViewer_->Details();
    if (!Details.viewerSessions_ || Details.documentState_["documents"].toArray().size() != 1) return {};
    auto At = S.request_.source_->Describe().locator_;
    // 다른 이름으로 저장했으면 그 파일이 원본이다.
    const auto Path = Record["path"].toString();
    if (!Path.isEmpty() && Record["sourceToken"].toString().isEmpty() && Record["canSave"].toBool() && Record["recoveryNotice"].toString().isEmpty())
        At = {QDir::fromNativeSeparators(Path).startsWith("//") ? hc::storage::LocatorKind::Smb : hc::storage::LocatorKind::Local,
            QDir::toNativeSeparators(Path).toStdString()};
    if ((At.kind_ != hc::storage::LocatorKind::Local && At.kind_ != hc::storage::LocatorKind::Smb) || !At.nesting_.empty() || At.root_.empty()) return {};
    return hc::ui::UnsavedDocument{std::move(At), Record["sessionId"].toString()};
}
bool QtViewerSurface::HasChanges() const
{
    if (!state_->pluginViewer_) return false;
    const auto Details = state_->pluginViewer_->Details();
    return Details.documentChannel_ && std::ranges::any_of(Details.documentState_["documents"].toArray(), [](const QJsonValue& Item) {
        const auto Record = Item.toObject();
        return Record["dirty"].toBool() || Record["saving"].toBool() || Record["archivePending"].toBool() || Record["archiveUpdating"].toBool();
    });
}
bool QtViewerSurface::AsksToClose() const
{
    const auto& S = *state_;
    if (S.closeApproved_ || !S.pluginViewer_) return false;
    const auto Details = S.pluginViewer_->Details();
    if (!Details.externalArchive_ && !Details.directOriginal_ && (Details.idle_ || Details.viewer_.status_ != ViewerStatus::Ready)) return false;
    if (!Details.documentChannel_) return Details.externalArchive_ || (!Details.externalArchiveClosed_ && IsPinned());
    return HasChanges();
}
QString QtViewerSurface::DirtyName() const
{
    const auto& S = *state_;
    if (!AsksToClose() || !S.request_.source_) return {};
    const auto Details = S.pluginViewer_->Details();
    if (!Details.documentChannel_ || Details.directOriginal_ || Details.externalArchive_) return {};
    bool Dirty = false;
    for (const auto& Item : Details.documentState_["documents"].toArray()) {
        const auto Record = Item.toObject();
        if (Record["saving"].toBool() || Record["archivePending"].toBool() || Record["archiveUpdating"].toBool()) return {};
        Dirty |= Record["dirty"].toBool();
    }
    return Dirty ? QString::fromStdString(S.request_.source_->Describe().name_) : QString{};
}
bool QtViewerSurface::PrepareExit()
{
    auto& S = *state_;
    S.exit_ = 0; S.exitSession_.clear();
    QJsonObject Request{{"action", "prepareClose"}};
    if (const auto Document = Unsaved()) {
        const auto Record = activeDocument();
        S.exitSession_ = Document->session_;
        Request = {{"action", "park"}, {"sessionId", Document->session_}, {"documentId", Record["documentId"]}, {"generation", Record["generation"]}};
    } else if (!CanUnpin()) return false;
    const auto Sent = S.pluginViewer_->SendDocument(std::move(Request));
    if (!Sent.HasValue()) return false;
    S.exit_ = Sent.Value();
    return true;
}
QtViewerSurface::Exit QtViewerSurface::ExitState() const
{
    const auto& S = *state_;
    const bool Keeping = !S.exitSession_.isEmpty();
    const auto Details = S.pluginViewer_->Details();
    // 뷰어가 끝났으면 마지막으로 쓴 복구 사본이 남아 있다.
    if (Details.idle_ || !Details.documentChannel_) return Keeping ? Exit::Kept : Exit::Clean;
    if (!Details.HasDocumentState(S.exit_)) return Exit::Waiting;
    const bool Same = Details.commandSequence_ == S.exit_;
    if (!Keeping) return Same && !Details.commandError_ && Details.documentReply_["canClose"].toBool() ? Exit::Clean : Exit::Retry;
    // 다른 요청이 답을 덮었거나 5초 안에 끝나지 않았으면 상태에 남은 결과를 본다.
    const bool Late = !Same || (Details.commandError_ && Details.commandError_->code_ == "document-session-timeout");
    const auto Reply = Late ? Details.documentState_["sessionResult"].toObject() : Details.documentReply_;
    if (Reply["pending"].toBool()) return Exit::Waiting;
    if (Reply["parked"].toBool() && Reply["sessionId"] == S.exitSession_) return Exit::Kept;
    const auto Code = !Late && Details.commandError_ ? QString::fromStdString(Details.commandError_->code_) : Reply["error"].toString();
    // 복구 사본을 쓰는 중이었거나 그 사이에 더 고쳤다.
    static const QSet<QString> Again{"document-session-checkpoint", "document-session-busy", "document-session-changed",
        "document-recovery-locked", "document-stale-generation"};
    return Again.contains(Code) ? Exit::Retry : Exit::Refused;
}
std::optional<hc::ui::UnsavedItem> QtViewerSurface::Content() const
{
    const auto Record = heldDocument();
    if (Record.isEmpty()) return {};
    return hc::ui::UnsavedItem{hc::ui::UnsavedItem::Kind::Document, Record["documentId"].toString(), Record["revision"].toString()};
}
hc::ui::CloseReply QtViewerSurface::Check(const hc::ui::UnsavedItem& Approved)
{
    using hc::ui::CloseReply;
    auto& S = *state_;
    if (!S.pluginViewer_) return CloseReply::Closed;
    const auto Details = S.pluginViewer_->Details();
    if (Details.idle_ || !Details.documentChannel_) return CloseReply::Closed;
    if (!S.check_) {
        // 이 요청을 처리한 뒤의 상태에는 그 전에 친 글자가 모두 들어 있다.
        if (const auto Sent = S.pluginViewer_->SendDocument({{"action", "prepareClose"}}); Sent.HasValue()) S.check_ = Sent.Value();
        return CloseReply::Waiting;
    }
    if (!Details.HasDocumentState(S.check_)) return CloseReply::Waiting;
    S.check_ = 0;
    const auto Now = Content();
    return !Now || *Now == Approved ? CloseReply::Closed : CloseReply::Refused;
}
bool QtViewerSurface::NeedsReply() const
{
    const auto& S = *state_;
    if (!S.pluginViewer_) return false;
    const auto Details = S.pluginViewer_->Details();
    if (!Details.documentChannel_ || Details.idle_ || Details.viewer_.status_ != ViewerStatus::Ready) return false;
    if (HasChanges() || (S.resumed_ && !activeDocument().isEmpty())) return true;
    // 사용자가 들어간 문서는 마지막 편집이 아직 상태에 나타나지 않았을 수 있다. 읽는 중에는 고칠 수 없다.
    const auto Record = heldDocument();
    return !Record.isEmpty() && !Record["loading"].toBool() && (WasInteracted() || IsPinned());
}
hc::ui::CloseReply QtViewerSurface::Retire(const std::optional<hc::ui::UnsavedItem>& Approved)
{
    using hc::ui::CloseReply;
    auto& S = *state_;
    // 따라가기가 답을 기다리는 중이면 그것부터 마친다.
    if (S.resuming_) return CloseReply::Waiting;
    if (!S.pluginViewer_) return CloseReply::Closed;
    const auto Details = S.pluginViewer_->Details();
    if (Details.idle_ || !Details.documentChannel_ || Details.viewer_.status_ != ViewerStatus::Ready) return CloseReply::Closed;
    const bool Empty = Details.documentState_["documents"].toArray().isEmpty();
    if (!S.retire_) {
        const auto Record = heldDocument();
        if (Record.isEmpty()) return Empty ? CloseReply::Closed : CloseReply::Waiting;
        QJsonObject Request{{"action", "close"}, {"documentId", Record["documentId"]}};
        // 지금 상태의 편집 번호를 읽어 보내면 답한 뒤에 고친 것까지 버린다. 답한 것을 그대로 보내고 뷰어가 견준다.
        if (Approved) {
            Request["documentId"] = Approved->id_;
            Request["discard"] = true;
            Request["revision"] = Approved->version_;
        }
        if (const auto Sent = S.pluginViewer_->SendDocument(std::move(Request)); Sent.HasValue()) S.retire_ = Sent.Value();
        return CloseReply::Waiting;
    }
    if (!Details.HasDocumentState(S.retire_)) return CloseReply::Waiting;
    if (Empty) return CloseReply::Closed;
    const bool Same = Details.commandSequence_ == S.retire_;
    if (Same && !Details.commandError_) return CloseReply::Waiting;
    S.retire_ = 0;
    // 다른 요청이 답을 덮었거나, 저장하거나 복구 사본을 쓰는 중이었다. 다시 청한다.
    return !Same || Details.commandError_->code_ == "document-close-busy" || Details.commandError_->code_ == "document-session-busy"
        ? CloseReply::Waiting : CloseReply::Refused;
}
void QtViewerSurface::KeepOpen()
{
    state_->closeApproved_ = false;
    state_->retire_ = 0;
}
bool QtViewerSurface::Settled(QString& Error) const
{
    const auto Record = activeDocument();
    if (Record.isEmpty() || Record["loading"].toBool()) return false;
    if (Record["lifecycle"] == "ready") return true;
    Error = Record["error"].toString();
    return !Error.isEmpty();
}
bool QtViewerSurface::Unpin()
{
    auto& S = *state_;
    if (S.request_.purpose_ == ViewerPurpose::QuickPreview && !IsPinned()) return true;
    if (!CanUnpin()) return false;
    S.previewPinned_ = false; S.pluginViewer_->LeavePreview();
    return true;
}
QMenu* QtViewerSurface::OptionsMenu() const { return state_->options_; }
void QtViewerSurface::SetBare() { state_->bare_ = true; state_->SyncChrome(); }
void QtViewerSurface::SetFullscreen(bool Active, const QString& Key)
{ if (state_->pluginViewer_) state_->pluginViewer_->SetFullscreen(Active, Key); }
void QtViewerSurface::ResumeFollowing(bool Automatic)
{
    auto& S = *state_;
    if (!Automatic) emit ReturnFocusRequested();
    if (!S.pluginViewer_ || !S.pluginViewer_->Details().documentChannel_) {
        if (!Automatic && RequestClose()) { Close(); emit FollowSelectionRequested(true); }
        return;
    }
    // 앞의 따라가기가 답을 기다리는 중이면 그것이 마친다. 그 사이에 누른 닫기도 그쪽이 기억한다.
    if (S.resuming_) return;
    const auto Id = S.pluginViewer_->Snapshot().id_;
    const auto Sent = S.pluginViewer_->SendDocument({{"action", "prepareClose"}});
    if (!Sent.HasValue()) return;
    S.resuming_ = true; S.leaving_ = false;
    auto* Timer = new QTimer(this); Timer->setInterval(25);
    connect(Timer, &QTimer::timeout, this, [this, Timer, Id, Automatic, Sequence = Sent.Value(), Attempts = 0]() mutable {
        const auto Details = state_->pluginViewer_->Details();
        const bool Gone = Details.viewer_.id_ != Id || ++Attempts > 400;
        if (!Gone && !Details.HasDocumentState(Sequence)) return;
        Timer->stop(); Timer->deleteLater();
        state_->resuming_ = false;
        // 답한 뒤에 고쳤거나 압축 파일에 아직 넣지 않은 것이 있으면 문서를 바꾸지 않는다.
        const bool Clean = !Gone && Details.commandSequence_ == Sequence && !Details.commandError_ && Details.documentReply_["canClose"].toBool()
            && !std::ranges::any_of(Details.documentState_["documents"].toArray(), [](const QJsonValue& Item) {
                const auto Record = Item.toObject();
                return Record["dirty"].toBool() || Record["saving"].toBool() || Record["archivePending"].toBool() || Record["archiveUpdating"].toBool();
            });
        // 닫을지는 문서를 가진 뷰어가 지금 상태로 정한다.
        if (std::exchange(state_->leaving_, false)) {
            if (RequestClose()) emit CloseRequested();
            return;
        }
        if (Gone) return;
        if (Automatic) {
            // 마지막 키 입력까지 확인한 뒤 패널이 현재 선택을 다시 비교한다.
            if (Clean && !IsPinned()) {
                state_->pluginViewer_->LeavePreview();
                emit FollowSelectionRequested(false);
            }
            return;
        }
        if (Clean) {
            Close(); emit FollowSelectionRequested(true);
        } else state_->Notice(tr("미저장 변경 또는 진행 중인 작업이 있습니다. 저장을 마친 뒤 선택 따라가기를 누르십시오."));
    });
    Timer->start();
}
bool QtViewerSurface::RequestClose()
{
    auto& S = *state_;
    if (S.closeApproved_ || !S.pluginViewer_) return true;
    const auto Details = S.pluginViewer_->Details();
    // Loading and retired sessions cannot acknowledge document commands.
    if (!Details.externalArchive_ && !Details.directOriginal_
        && (Details.idle_ || Details.viewer_.status_ != ViewerStatus::Ready)) return true;
    if (!Details.documentChannel_) {
        if (Details.externalArchive_ && Details.idle_) {
            hc::ui::MessageDialog::warning(this, tr("압축 편집본 보존"),
                tr("플러그인이 종료되어 자동 반영을 완료하지 못했습니다. 편집본을 다른 위치에 복사하거나 다시 열어 복구할 수 있습니다.\n%1").arg(Details.externalArchiveDraft_));
            S.closeApproved_ = true; return true;
        }
        if (!Details.externalArchiveClosed_ && IsPinned() && hc::ui::MessageDialog::question(this, tr("미리보기 닫기"),
            tr("이 플러그인은 미저장 상태를 알려주지 않습니다. 플러그인에서 변경 내용을 저장했는지 확인한 뒤 닫으십시오.\n미리보기를 닫으시겠습니까?"),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) return false;
        if (Details.externalArchive_ && !Details.externalArchiveDone_) { S.pluginViewer_->RequestArchiveClose(); return false; }
        S.closeApproved_ = true;
        return true;
    }
    // 같은 뷰어로 다른 문서를 여는 중이면, 보낸 닫기 요청을 새 문서가 지워 영영 닫히지 않는다. 고친 것이 없으면 바로 닫는다.
    // 들어간 적이 없는 미리 보기도 답을 기다리는 사이에 고른 파일로 바뀔 수 있다. 고칠 수 없었으므로 물을 것이 없다.
    const bool Following = S.request_.purpose_ == ViewerPurpose::QuickPreview && !IsPinned() && !WasInteracted();
    if ((!S.pluginViewer_->IsReady() || Following) && !S.resumed_ && !Details.externalArchive_ && !Details.directOriginal_ && !AsksToClose()) return true;
    // 지금 보내면 따라가기가 문서를 다시 열면서 이 요청까지 버린다.
    if (S.resuming_) { S.leaving_ = true; return false; }
    // The helper owns saving and its modal confirmation. Never block the GUI on IPC.
    const auto Sent = S.pluginViewer_->SendDocument({{"action", "requestViewerClose"}});
    if (!Sent.HasValue()) S.Notice(tr("문서 닫기를 요청할 수 없습니다. 문서 상태를 확인하십시오."));
    return false;
}
QString QtViewerSurface::SelectedPluginName() const
{
    return state_->selectedPlugin_ ? state_->selectedPlugin_->name_ : QString{};
}
bool QtViewerSurface::IsReady() const
{
    if (!state_->ready_) return false;
    if ((state_->selectedPlugin_ || state_->automaticPlugin_) && state_->pluginViewer_)
        return state_->pluginViewer_->IsReady();
    return true;
}
void QtViewerSurface::SetReturnKey(QKeyCombination Key) { if (state_->pluginViewer_) state_->pluginViewer_->SetReturnKey(Key); }
ViewerSnapshot QtViewerSurface::Snapshot() const
{
    if ((state_->selectedPlugin_ || state_->automaticPlugin_) && state_->pluginViewer_) return state_->pluginViewer_->Snapshot();
    if (state_->handle_) return state_->handle_->session_->Snapshot();
    ViewerSnapshot Closed; Closed.status_ = ViewerStatus::Closed; return Closed;
}
void QtViewerSurface::poll()
{
    auto& S = *state_; S.service_.Collect();
    if (S.inserting_)
    {
        QElapsedTimer Slice; Slice.start();
        while (S.inserted_ < S.document_->text_.size() && Slice.elapsed() < 8)
        {
            auto Count = std::min<std::size_t>(8192, S.document_->text_.size() - S.inserted_);
            const auto Last = S.document_->text_[S.inserted_ + Count - 1];
            if (Last >= 0xd800 && Last <= 0xdbff && S.inserted_ + Count < S.document_->text_.size()) --Count;
            S.insertion_.insertText(QString::fromUtf16(S.document_->text_.data() + S.inserted_, Count)); S.inserted_ += Count;
        }
        if (S.inserted_ == S.document_->text_.size())
        {
            S.inserting_ = false; S.insertion_.endEditBlock(); S.insertion_ = QTextCursor{};
            S.text_->document()->setLayoutEnabled(true); S.text_->moveCursor(QTextCursor::Start); finishPresentation();
        }
        return;
    }
    if (!S.handle_ || !S.handle_->opened_.valid()) { S.timer_->stop(); return; }
    if (S.handle_->opened_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
    { const auto Snapshot = S.handle_->session_->Snapshot(); S.status_->setText(tr("읽는 중: %1 / %2 byte").arg(Snapshot.bytesRead_).arg(Snapshot.source_.size_)); return; }
    auto Opened = S.handle_->opened_.get();
    if (!Opened.HasValue()) { fail(QString::fromStdString(Opened.Failure().code_)); return; }
    S.document_ = S.handle_->session_->Document(); present();
}
void QtViewerSurface::present()
{
    auto& S = *state_; if (!S.document_) return;
    const auto Id = QString::fromStdString(S.handle_->session_->Snapshot().id_);
    S.ready_ = false; QPointer<QtViewerSurface> Guard(this); emit Presenting(Id);
    // Observers may replace or destroy a surface while reacting to its phase.
    if (!Guard || !state_->handle_ || QString::fromStdString(state_->handle_->session_->Snapshot().id_) != Id) return;
    S.ready_ = false;
    if (S.inserting_) S.insertion_.endEditBlock();
    S.inserting_ = false; S.insertion_ = QTextCursor{};
    S.text_->clear(); S.markdown_->clear(); S.image_->SetDocument({});
    S.text_->ClearSource(); S.previousPart_->setVisible(false); S.nextPart_->setVisible(false);
    S.source_->setEnabled(S.document_->kind_ == ViewerKind::Markdown); S.fit_->setEnabled(S.document_->kind_ == ViewerKind::Image);
    if (S.document_->kind_ == ViewerKind::Image)
    { S.pages_->setCurrentWidget(S.imageScroll_); S.image_->SetDocument(S.document_); S.fitImage_ = true; updateImage(); finishPresentation(); }
    else if (S.document_->kind_ == ViewerKind::Markdown && !S.source_->isChecked())
    { S.pages_->setCurrentWidget(S.markdown_); S.markdown_->setMarkdown(QString::fromStdU16String(S.document_->text_)); finishPresentation(); }
    else
    {
        if (S.text_->SetPagedSource(S.document_))
        {
            S.pages_->setCurrentWidget(S.text_); S.previousPart_->setVisible(true); S.nextPart_->setVisible(true);
            finishPresentation(); return;
        }
        S.pages_->setCurrentWidget(S.text_); S.inserted_ = 0; S.inserting_ = true;
        // Reflowing a multi-megabyte paragraph after every insertion is
        // quadratic. Populate incrementally, then lay out the document once.
        S.text_->document()->setLayoutEnabled(false);
        S.insertion_ = QTextCursor(S.text_->document()); S.insertion_.beginEditBlock();
        S.status_->setText(tr("본문을 표시하는 중…")); S.timer_->start();
    }
}
void QtViewerSurface::finishPresentation()
{
    auto& S = *state_; S.ready_ = true; S.timer_->stop(); S.stop_->setEnabled(false); S.SyncChrome();
    const auto Info = S.handle_->session_->Snapshot();
    S.status_->setText(tr("%1 · 읽기 전용 · %2").arg(QString::fromStdString(Info.source_.name_),
        S.document_->kind_ == ViewerKind::Image ? tr("%1 × %2").arg(S.document_->width_).arg(S.document_->height_) : QString::fromStdString(S.document_->encoding_)));
    setFocusProxy(S.pages_->currentWidget());
    if (S.text_->IsPaged()) S.text_->pageChanged_();
    emit Ready(QString::fromStdString(Info.id_));
}
void QtViewerSurface::fail(const QString& Code)
{
    auto& S = *state_; S.timer_->stop(); S.ready_ = S.inserting_ = false; S.stop_->setEnabled(false);
    S.failed_ = true; S.notice_->stop(); S.SyncChrome();
    S.status_->setText(tr("파일을 표시할 수 없습니다. 보기 메뉴에서 텍스트 또는 인코딩을 선택할 수 있습니다.\n%1").arg(hc::ui::ErrorText(Code))); emit Failed(Code);
}
void QtViewerSurface::updateImage()
{
    auto& S = *state_; if (!S.document_ || S.document_->kind_ != ViewerKind::Image) return;
    if (S.fitImage_) S.imageScale_ = std::min(static_cast<double>(S.imageScroll_->viewport()->width()) / S.document_->width_, static_cast<double>(S.imageScroll_->viewport()->height()) / S.document_->height_);
    const auto LongSide = std::max(S.document_->width_, S.document_->height_);
    const auto Minimum = S.fitImage_ ? 1.0 / LongSide : 0.01;
    S.imageScale_ = std::clamp(S.imageScale_, Minimum, std::min(16.0, static_cast<double>(QWIDGETSIZE_MAX) / LongSide));
    S.image_->resize(std::max(1, static_cast<int>(S.document_->width_ * S.imageScale_)), std::max(1, static_cast<int>(S.document_->height_ * S.imageScale_)));
}
QtViewerSurface::DocumentInfo QtViewerSurface::CurrentDocument() const
{
    DocumentInfo Info;
    const auto Record = activeDocument();
    const auto View = Record["view"].toObject();
    if (View.isEmpty()) return Info;
    Info.path_ = Record["path"].toString(); Info.name_ = Record["displayName"].toString();
    Info.dirty_ = Record["dirty"].toBool();
    Info.kind_ = View["viewId"].toString();
    Info.encoding_ = View["encoding"].toString();
    Info.imageFormat_ = View["imageFormat"].toString().toUpper();
    if (Info.imageFormat_ == "JPG") Info.imageFormat_ = "JPEG";
    if (Info.kind_ == "image") Info.imageSize_ = QSize(View["width"].toInt(),View["height"].toInt());
    Info.reading_ = Info.kind_ == "image" && View["reading"].toObject()["pageCount"].toInt() > 0;
    if (Info.kind_ == "pdf") {
        Info.total_ = View["pageCount"].toInt();
        const int Page = View["page"].toInt(-1);
        if (Page >= 0 && Page < Info.total_) Info.current_ = Page + 1;
    } else if (const auto Position = View["officePosition"].toObject(); hc::document::IsOfficePosition(Position)) {
        Info.current_ = Position["current"].toInt();
        Info.total_ = Position["total"].toInt();
    }
    Info.devicePixelRatio_ = state_->pluginViewer_->Details().documentState_["dpr"].toDouble();
    Info.compact_ = View["visibleChrome"].isArray();
    Info.visibleChrome_ = View["visibleChrome"].toVariant().toStringList();
    for (const auto* Part : {"sidebar","annotations","ruler","findBar"})
        if (View[Part].toBool()) Info.visibleChrome_ << Part;
    Info.fitted_ = View["fitted"].toBool();
    return Info;
}

QList<hc::ui::DocumentKey> QtViewerSurface::DocumentKeys() const
{
    QList<hc::ui::DocumentKey> Result;
    if (!state_->ready_ || !state_->selectedPlugin_ || !state_->pluginViewer_) return Result;
    for (const auto& Item : state_->pluginViewer_->Details().documentState_["hostKeys"].toArray()) {
        const auto Key = Item.toObject();
        Result.append({Key["id"].toString(), Key["label"].toString(), Key["key"].toString()});
    }
    return Result;
}

void QtViewerSurface::RunDocumentKey(const QString& Id)
{
    if (state_->ready_ && state_->pluginViewer_) state_->pluginViewer_->SendDocument({{"action", "hostKey"}, {"id", Id}});
}

QJsonObject QtViewerSurface::activeDocument() const
{
    return state_->ready_ && state_->selectedPlugin_ ? heldDocument() : QJsonObject{};
}

QJsonObject QtViewerSurface::heldDocument() const
{
    if (!state_->pluginViewer_) return {};
    const auto State = state_->pluginViewer_->Details().documentState_;
    for (const auto& Entry : State["documents"].toArray()) {
        const auto Record = Entry.toObject();
        if (Record["documentId"] == State["activeDocumentId"]) return Record;
    }
    return {};
}

std::optional<int> QtViewerSurface::SearchCount() const
{
    const auto Count = activeDocument()["view"].toObject()["searchCount"];
    if (!Count.isDouble()) return {};
    return Count.toInt();
}

bool QtViewerSurface::FindPhrase(const QString& Phrase, Qt::CaseSensitivity Case, bool WholeWords)
{
    auto& S = *state_;
    if (!S.ready_ || Phrase.isEmpty()) return false;
    const bool Sensitive = Case == Qt::CaseSensitive;
    if (S.selectedPlugin_ && S.pluginViewer_) {
        if (!S.pluginViewer_->CanSearch()) return false;
        if (S.pluginViewer_->Details().documentChannel_) {
            const auto Record = activeDocument();
            const auto View = Record["view"].toObject()["viewId"].toString();
            const bool Pdf = View == "pdf";
            if ((!Pdf && View != "text") || (Pdf && (Sensitive || WholeWords))) return false;
            return S.pluginViewer_->SendDocument({{"action",Pdf ? "pdf.search" : "text.find"},
                {"documentId",Record["documentId"]},{"text",Phrase},{"caseSensitive",Sensitive},
                {"wholeWords",WholeWords}}).HasValue();
        }
        if (Sensitive || WholeWords) return false;
        S.pluginViewer_->Search(Phrase,false);
        return true;
    }
    if (!S.document_ || S.document_->kind_ == ViewerKind::Image) return false;
    const bool Text = S.pages_->currentWidget() == S.text_;
    if (Text && S.text_->IsPaged()) {
        if (Sensitive || WholeWords) return false;
        S.text_->FindSource(Phrase,false);
        return true;
    }
    QTextDocument::FindFlags Flags;
    Flags.setFlag(QTextDocument::FindCaseSensitively,Sensitive);
    Flags.setFlag(QTextDocument::FindWholeWords,WholeWords);
    if (Text) {
        S.text_->moveCursor(QTextCursor::Start);
        S.text_->find(Phrase,Flags);
    } else {
        S.markdown_->moveCursor(QTextCursor::Start);
        S.markdown_->find(Phrase,Flags);
    }
    return true;
}

void QtViewerSurface::find(bool Backward)
{
    if (state_->ready_ && state_->selectedPlugin_ && state_->pluginViewer_) { state_->pluginViewer_->Search(state_->search_->text(), Backward); return; }
    auto& S = *state_; if (!S.ready_ || !S.document_ || S.search_->text().isEmpty() || S.document_->kind_ == ViewerKind::Image) return;
    const auto Flags = Backward ? QTextDocument::FindBackward : QTextDocument::FindFlags{};
    if (S.pages_->currentWidget() == S.text_ && S.text_->IsPaged())
    { if (!S.text_->FindSource(S.search_->text(), Backward)) S.status_->setText(tr("일치하는 내용이 없습니다.")); return; }
    const auto Find = [&] { return S.pages_->currentWidget() == S.text_ ? S.text_->find(S.search_->text(), Flags) : S.markdown_->find(S.search_->text(), Flags); };
    if (Find()) return;
    if (S.pages_->currentWidget() == S.text_) S.text_->moveCursor(Backward ? QTextCursor::End : QTextCursor::Start);
    else S.markdown_->moveCursor(Backward ? QTextCursor::End : QTextCursor::Start);
    if (!Find()) S.status_->setText(tr("일치하는 내용이 없습니다."));
}
void QtViewerSurface::Execute(const QString& Command)
{
    if (Command == "save" && state_->pluginViewer_ && state_->pluginViewer_->Details().documentChannel_) {
        state_->pluginViewer_->SendDocument({{"action", "save"}, {"documentId", activeDocument()["documentId"]}});
        return;
    }
    auto& S = *state_;
    if (Command == "cancel") {
        if (RequestClose()) {
            if (S.request_.purpose_ == ViewerPurpose::QuickPreview) emit CloseRequested();
            else Close();
        }
        return;
    }
    if (Command == "find") { S.searchBar_->show(); S.search_->setFocus(); S.search_->selectAll(); return; }
    if (Command == "previous-part" || Command == "next-part") { S.text_->Page(Command == "next-part"); return; }
    if (S.selectedPlugin_ && S.pluginViewer_) { S.pluginViewer_->Execute(Command); return; }
    if (!S.document_) return;
    if (Command == "source") { S.source_->toggle(); return; }
    if (Command == "wrap") { S.wrap_->toggle(); return; }
    if (S.document_->kind_ == ViewerKind::Image)
    {
        if (Command == "fit") S.fitImage_ = true;
        else if (Command == "original-size") { S.fitImage_ = false; S.imageScale_ = 1; }
        else if (Command == "zoom-in" || Command == "zoom-out") { S.fitImage_ = false; S.imageScale_ *= Command == "zoom-in" ? 1.25 : 0.8; }
        updateImage(); return;
    }
    const int Step = Command == "zoom-in" ? 1 : Command == "zoom-out" ? -1 : 0;
    if (Step)
    {
        if (S.text_->font().pointSizeF() + Step >= 8 && S.text_->font().pointSizeF() + Step <= 48) S.text_->zoomIn(Step);
        if (S.markdown_->font().pointSizeF() + Step >= 8 && S.markdown_->font().pointSizeF() + Step <= 48) S.markdown_->zoomIn(Step);
    }
    else if (Command == "copy") { if (S.pages_->currentWidget() == S.text_) S.text_->copy(); else S.markdown_->copy(); }
}
bool QtViewerSurface::eventFilter(QObject* Object, QEvent* Event)
{
    if (Object == state_->imageScroll_->viewport() && Event->type() == QEvent::Resize) updateImage();
    if (Object == state_->search_ && Event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(Event)->key() == Qt::Key_Escape)
    { state_->searchBar_->hide(); state_->pages_->currentWidget()->setFocus(); return true; }
    return QWidget::eventFilter(Object, Event);
}
