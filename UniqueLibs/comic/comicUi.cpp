#include "stdafx.h"
#include "comicUi.hpp"

/// 모듈
/// UIs
#include "HyperCommander/UIs/cmpPanel.hpp"
#include "HyperCommander/UIs/panelSet.hpp"
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicBatchView.hpp"
#include "comicBrowser.hpp"
#include "comicSettingsPage.hpp"
#include "comicDetailView.hpp"
#include "comicFinder.hpp"
#include "comicPopup.hpp"
#include "UniqueLibs/document/markdownProcessView.hpp"
#include "UniqueLibs/listingRows.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <fmwidgets/SegmentedControl.h>
#include <QFileSystemWatcher>
#include <QFutureWatcher>
#include <QLocale>
#include <QShortcut>
#include <QtConcurrent/QtConcurrentRun>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicUi, "hc.comic.ui")

namespace hc::comic
{
    using namespace storage;
    namespace
    {
        CGridView* FileGrid(CmpPanel* Panel)
        {
            return !Panel || Panel->CurrentTabIndex() < 0 ? nullptr : qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex()));
        }
        CmpPanel* PanelOf(QWidget* Of)
        {
            for (; Of; Of = Of->parentWidget()) if (auto* Panel = qobject_cast<CmpPanel*>(Of)) return Panel;
            return nullptr;
        }
        QString Subject(const QStringList& Paths) { return Paths.size() == 1 ? QFileInfo(Paths.front()).fileName() : QObject::tr("%1개").arg(Paths.size()); }
        // Runs Work away from the window; Then gets its value back on this thread.
        template <class Value> void Later(QObject* Owner, std::function<Value()> Work, std::function<void(Value)> Then)
        {
            auto* Watch = new QFutureWatcher<std::shared_ptr<Value>>(Owner);
            QObject::connect(Watch, &QFutureWatcherBase::finished, Owner, [Watch, Then = std::move(Then)] {
                Watch->deleteLater();
                if (Watch->future().resultCount()) Then(std::move(*Watch->result()));
            });
            Watch->setFuture(QtConcurrent::run([Work = std::move(Work)] { return std::make_shared<Value>(Work()); }));
        }
    }

    QStringList BookPaths(const QStringList& Paths)
    {
        QStringList Out;
        for (const auto& Path : Paths) if (MayHoldBook(Path) || QFileInfo(Path).isDir()) Out << QDir::cleanPath(QDir::fromNativeSeparators(Path));
        return Out;
    }

    ComicUi::ComicUi(ComicHost* Host, QWidget* Main) : QObject(Main), host_(Host), main_(Main)
    {
        // Moving through a list reads only the file where the cursor stays.
        followTimer_.setSingleShot(true); followTimer_.setInterval(150);
        connect(&followTimer_, &QTimer::timeout, this, &ComicUi::followNow);
        editTimer_.setSingleShot(true); editTimer_.setInterval(200);
        connect(&editTimer_, &QTimer::timeout, this, &ComicUi::readXml);
        switch_ = new QShortcut(QKeySequence(defaults::AuxiliaryShortcut("comic.switch")), Main); switch_->setEnabled(false);
        connect(switch_, &QShortcut::activated, this, [this] {
            auto* Place = bar_ ? static_cast<QWidget*>(bar_) : static_cast<QWidget*>(view_);
            if (!Place) return;
            if (!Place->isAncestorOf(QApplication::focusWidget())) { focusPlace(); return; }
            if (source_) source_->SetFocusView(source_->UseFileTab());
        });
    }
    ComicUi::~ComicUi() { stop_.request_stop(); }
    ComicBar* ComicUi::Bar() const { return bar_; }
    ComicDetailView* ComicUi::View() const { return view_; }
    ComicPopup* ComicUi::Popup() const { return popup_; }
    ComicBrowser* ComicUi::Browser() const { return browser_; }
    ComicBatchWindow* ComicUi::Window() const { return window_; }
    ComicRunDialog* ComicUi::Saving() const { return saving_; }

    std::shared_ptr<ComicSession> ComicUi::begin()
    {
        auto Out = std::make_shared<ComicSession>(host_, ComicSettings::Load());
        auto* Finder = new ComicFinder(Out.get(), host_->Lookup());
        connect(Finder, &ComicFinder::browserRequested, this, [this, Finder = QPointer<ComicFinder>(Finder)](const QString& Query, const QUrl& Page, bool Direct) { if (Finder) browse(Finder, Query, Page, Direct); }, Qt::QueuedConnection);
        connect(Finder, &ComicFinder::changed, this, [this, Finder] { if (browser_ && browser_->Quiet() && Finder->Now() != ComicFinder::State::Searching) browser_->deleteLater(); });
        return Out;
    }
    void ComicUi::openServices()
    {
        const bool Back = popup_ && popup_->isVisible(); if (Back) popup_->Suspend();
        host_->OpenServices();
        if (Back && popup_) popup_->Resume();
        adopt();
        if (const auto Session = session_.lock()) if (auto* Finder = ComicFinder::Of(*Session)) { emit Finder->changed(); Finder->SearchOnce(); }
    }
    void ComicUi::openSettings()
    {
        const bool Back = popup_ && popup_->isVisible(); if (Back) popup_->Suspend();
        host_->OpenSettings();
        if (Back && popup_) popup_->Resume();
        adopt();
    }
    void ComicUi::adopt()
    {
        const auto Session = session_.lock(); if (!Session || Session->Saving()) return;
        const auto Before = Session->Settings(), Now = ComicSettings::Load(); if (Now == Before) return;
        Session->Adjust(Now); if (Now.names_ != Before.names_) Session->ReadAgain();
    }
    // The name with its folder: that is what the rules read.
    static QString TrialName(const QString& Path) { const QFileInfo File(Path); const auto Folder = File.dir().dirName(); return Folder.isEmpty() ? File.fileName() : Folder + '/' + File.fileName(); }
    bool ComicUi::editRules(const QString& Name, QWidget* Parent)
    {
        auto Settings = ComicSettings::Load(); ComicRulesDialog Dialog(Settings.names_, Parent); if (!Name.isEmpty()) Dialog.Try(Name);
        if (Dialog.exec() != QDialog::Accepted || Dialog.Rules() == Settings.names_) return false;
        Settings.names_ = Dialog.Rules(); Settings.Save(); adopt(); return true;
    }
    void ComicUi::afterReading(std::function<void(ComicFinder*)> Do)
    {
        const auto Session = session_.lock(); auto* Finder = Session ? ComicFinder::Of(*Session) : nullptr; if (!Finder) return;
        auto* Once = new QObject(Finder);
        const auto Go = [Once, Finder, Do, Of = Session.get()] {
            if (Of->Reading()) return;
            disconnect(Of, nullptr, Once, nullptr); Once->deleteLater(); if (Finder->OneWork()) Do(Finder); };
        if (Session->Reading()) connect(Session.get(), &ComicSession::changed, Once, Go); else Go();
    }
    void ComicUi::browse(ComicFinder* Finder, const QString& Query, const QUrl& Page, bool Direct, ComicBatchWindow* Window, int Work)
    {
        if (browser_ && !browser_->Quiet()) return;
        auto* Parent = Window ? static_cast<QWidget*>(Window) : main_;
        const bool Back = !Window && popup_ && popup_->isVisible();
        const auto Suspend = [&] { if (Back && popup_ && popup_->isVisible()) popup_->Suspend(); };
        if (auto Settings = ComicSettings::Load(); Direct && !Settings.ridiNotice_) {
            Suspend();
            hc::ui::MessageDialog Ask(QMessageBox::Question, tr("리디북스에서 바로 찾기"), DirectNotice(), QMessageBox::NoButton, main_);
            auto* Go = Ask.addButton(tr("바로 찾기"), QMessageBox::AcceptRole); auto* Pick = Ask.addButton(tr("브라우저에서 고르기"), QMessageBox::ActionRole); Ask.addButton(QMessageBox::Cancel); Ask.exec();
            if (Ask.clickedButton() == Go) { Settings.ridiNotice_ = true; Settings.Save(); if (Back && popup_) popup_->Resume(); }
            else if (Ask.clickedButton() == Pick) Direct = false;
            else { Finder->Stop(); if (Back && popup_) popup_->Resume(); return; }
        }
        if (browser_) delete browser_;
        auto* Surface = new hc::document::MarkdownProcessView(QStringLiteral("hc-rst-preview"), {"reader", "open"}); Surface->SetArguments({"--site"}); Surface->setObjectName("comicSite");
        browser_ = new ComicBrowser(Surface, [Surface](const QJsonObject& Message) { Surface->Send(Message); }, Parent); browser_->setAttribute(Qt::WA_DeleteOnClose);
        connect(Surface, &hc::document::MarkdownProcessView::Reported, browser_, &ComicBrowser::Report);
        ComicBrowser::Subject One; One.query_ = Query; One.page_ = Page; One.wanted_ = Finder->Wanted(); One.title_ = One.wanted_.title_; One.files_ = Finder->FilesOf();
        QList<ComicBrowser::Subject> Subjects{One}; QList<QPointer<ComicFinder>> Finders{Finder};
        // The other works without a certain result follow, one after the other.
        if (Window && !Direct) for (int I = 0; I < Window->Batch()->Count(); ++I) {
            const auto& Other = Window->Batch()->At(I); if (I == Work || Window->Batch()->Of(I) != ComicBatch::Verdict::Check || !Other.finder_->OneWork() || Other.files_.title_.isEmpty()) continue;
            ComicBrowser::Subject Next; Next.wanted_ = Other.finder_->Wanted(); Next.title_ = Next.wanted_.title_; Next.query_ = Other.finder_->Query(); Next.files_ = Other.finder_->FilesOf(); Next.detail_ = FormatCounts(Other.files_.files_); Next.page_ = Other.finder_->LinkedPage(); Subjects << Next; Finders << Other.finder_;
        }
        if (Window) Subjects.front().detail_ = FormatCounts(Window->Batch()->At(Work).files_.files_);
        const auto Id = QPointer<ComicFinder>(Finder);
        if (Direct) {
            connect(browser_, &ComicBrowser::results, this, [this, Id](const QList<FoundBook>& Books) { if (browser_) browser_->deleteLater(); if (Id) Id->Offer(Books); });
            connect(browser_, &ComicBrowser::blocked, this, [this, Id](RidiPage::Kind Kind) {
                if (browser_) browser_->deleteLater(); if (!Id) return;
                if (Kind == RidiPage::Kind::Check) Id->SetCheck(); else Id->Fail(tr("리디북스 검색 결과를 읽지 못했습니다. 브라우저에서 직접 고르세요.")); });
            browser_->ReadSearch(One); return;
        }
        Finder->Stop(); Suspend();
        connect(browser_, &ComicBrowser::used, this, [Finders, Window = QPointer<ComicBatchWindow>(Window)](int At, const QList<FoundBook>& Books) {
            const auto Finder = Finders.value(At); if (!Finder) return; Finder->Take(Books);
            if (Window) for (int I = 0; I < Window->Batch()->Count(); ++I) if (Window->Batch()->At(I).finder_ == Finder) Window->Batch()->Confirm(I);
        });
        if (!Window) connect(browser_, &QDialog::finished, this, [this] { if (popup_) popup_->Resume(); else focusPlace(); });
        browser_->setWindowModality(Qt::WindowModal); browser_->show(); browser_->Open(Subjects);
    }

    bool ComicUi::CanInvoke(CmpPanel* Panel, const QString&) const { return FileGrid(Panel); }

    void ComicUi::Invoke(CmpPanel* Panel, const QString& Id, const QModelIndex& Cursor)
    {
        if (Id == "hc.comic.settings") { openSettings(); return; }
        auto* Grid = FileGrid(Panel);
        if (!Grid) return;
        const auto Paths = BookPaths(Grid->ShellMenuPaths(Cursor.isValid() ? Cursor : Grid->CursorIndexForMenu()));
        if (Paths.isEmpty()) {
            hc::ui::MessageDialog::information(main_, tr("만화 정보"), tr("만화 파일(CBZ · CB7 · CBR · ZIP · 7Z · RAR)이나 이미지 폴더를 선택하세요."));
            return;
        }
        // One form is for one work. Files of several works, or a folder with books, have a window of their own.
        const bool Inside = Paths.size() == 1 && QFileInfo(Paths.front()).isDir() && !QDir(Paths.front()).entryList({"*.cbz", "*.cb7", "*.cbr"}, QDir::Files).isEmpty();
        if (Id == "hc.comic.find" || (Id == "hc.comic.edit" && !bar_ && !view_ && (Inside || (Paths.size() > 1 && GroupBooks(Paths).size() > 1)))) Find(Paths);
        else if (Id == "hc.comic.ridi") { Open(Panel, Paths); afterReading([](ComicFinder* Finder) { Finder->OpenBrowser(false); }); }
        else if (Id == "hc.comic.again") { Open(Panel, Paths); if (view_) view_->ShowTab(ComicDetailView::Tab::Match); afterReading([](ComicFinder* Finder) { Finder->Search(); }); }
        else if (Id == "hc.comic.remove") Remove(Paths);
        else if (Id == "hc.comic.undo") Undo(Paths);
        else if (Id == "hc.comic.xml") Open(Panel, {Paths.front()}, OpenPlace::Opposite, true);
        else Open(Panel, Paths, Id == "hc.comic.popup" ? std::optional(OpenPlace::Popup) : Id == "hc.comic.below" ? std::optional(OpenPlace::Below)
            : Id == "hc.comic.opposite" ? std::optional(OpenPlace::Opposite) : std::nullopt);
    }

    void ComicUi::Open(CmpPanel* Panel, const QStringList& Paths, std::optional<OpenPlace> Where, bool Xml)
    {
        if (!FileGrid(Panel) || Paths.isEmpty()) return;
        auto Session = session_.lock();
        const auto Settings = Session ? Session->Settings() : ComicSettings::Load();
        // An open place stays where the user put it.
        const auto Place = Where ? *Where : bar_ && source_ == Panel ? OpenPlace::Below : view_ && source_ == Panel ? OpenPlace::Opposite : Paths.size() == 1 ? Settings.single_ : Settings.several_;
        // A popup holds one file.
        show(Place == OpenPlace::Popup && Paths.size() > 1 ? OpenPlace::Opposite : Place, Panel, Paths, std::move(Session), Xml);
    }

    void ComicUi::EditBook(CGridView* Grid, const QString& Path, std::function<void()> Saved)
    {
        if (!Grid || Path.isEmpty()) return;
        auto Session = begin();
        connect(Session.get(), &ComicSession::saved, this, [Path, Saved = std::move(Saved)](const QStringList& Done) {
            for (const auto& Name : Done)
                if (!QDir::fromNativeSeparators(Name).compare(QDir::fromNativeSeparators(Path), Qt::CaseInsensitive)) { Saved(); break; }
        });
        openPopup(Grid, Path, std::move(Session));
    }

    void ComicUi::Find(const QStringList& Paths)
    {
        auto* Window = new ComicBatchWindow(host_, ComicSettings::Load(), Paths, main_); window_ = Window; Window->setAttribute(Qt::WA_DeleteOnClose);
        connect(Window, &ComicBatchWindow::settingsRequested, this, [this, Window = QPointer<ComicBatchWindow>(Window)] { host_->OpenServices(); if (Window) Window->Batch()->Retry(); });
        connect(Window, &ComicBatchWindow::rulesRequested, this, [this, Window = QPointer<ComicBatchWindow>(Window)] { if (Window && editRules({}, Window) && Window) Window->Batch()->Regroup(); });
        connect(Window, &ComicBatchWindow::browserRequested, this, [this, Window = QPointer<ComicBatchWindow>(Window)](int Work, const QString& Query, const QUrl& Page, bool Direct) {
            if (Window && Work < Window->Batch()->Count()) browse(Window->Batch()->At(Work).finder_, Query, Page, Direct, Window, Work); }, Qt::QueuedConnection);
        connect(Window, &ComicBatchWindow::saveRequested, this, [this, Window](const QList<SaveRow>& Rows) { save(Rows, Window); });
        Window->show();
    }
    void ComicUi::save(const QList<SaveRow>& Rows, ComicBatchWindow* From)
    {
        auto* Run = new ComicSaveRun(host_, Rows, ComicSettings::Load().keepDays_); auto* Dialog = new ComicRunDialog(Run, From); saving_ = Dialog; Dialog->setAttribute(Qt::WA_DeleteOnClose);
        // The save outlives the window it was started from.
        connect(From, &QDialog::finished, Dialog, [this, Dialog] { const bool Shown = Dialog->isVisible(); Dialog->setParent(main_, Dialog->windowFlags()); if (Shown) Dialog->show(); });
        connect(Run, &ComicSaveRun::finished, Dialog, [this, Dialog, Run, From = QPointer<ComicBatchWindow>(From)] {
            if (From) From->Batch()->Saved(Run->Rows());
            if (Dialog->isVisible()) return;
            host_->Message(tr("만화 정보 저장: %1").arg(Dialog->Headline())); if (Run->Failed()) Dialog->show(); else Dialog->deleteLater();
        });
        Dialog->show(); Run->Start();
    }

    void ComicUi::show(OpenPlace Where, CmpPanel* Source, const QStringList& Paths, std::shared_ptr<ComicSession> Session, bool Xml)
    {
        auto* Grid = FileGrid(Source);
        if (!Grid) return;
        if (Session && Session->Saving()) { focusPlace(); return; }
        const bool Same = source_ == Source && ((Where == OpenPlace::Below && bar_) || (Where == OpenPlace::Opposite && view_));
        if (!Same) leave();
        if (!Session) Session = begin();
        session_ = Session;
        if (Where == OpenPlace::Popup) { openPopup(Grid, Paths.front(), Session); return; }
        if (!Same && Where == OpenPlace::Below) {
            bar_ = new ComicBar(Session);
            connect(bar_, &ComicBar::settingsRequested, this, &ComicUi::openServices);
            connect(bar_, &ComicBar::closeRequested, this, &ComicUi::closeBar);
            connect(bar_, &ComicBar::statusChanged, Source, [Source, Bar = bar_] { if (Bar) Source->SetPaneStatus(Bar->Status()); });
            connect(bar_, &ComicBar::heightChosen, this, [](int Height) { auto Settings = ComicSettings::Load(); Settings.bottomHeight_ = Height; Settings.Save(); });
            connect(bar_, &ComicBar::xmlRequested, this, [this](const QString& Path) { if (source_) show(OpenPlace::Opposite, source_, {Path}, session_.lock(), true); }, Qt::QueuedConnection);
            connect(bar_, &ComicBar::placeRequested, this, [this](OpenPlace Next) { if (auto Now = session_.lock(); Now && source_ && !Now->Selected().isEmpty()) show(Next, source_, Now->Selected(), Now); }, Qt::QueuedConnection);
            Source->SetBottomPane(bar_);
        }
        if (!Same && Where == OpenPlace::Opposite) {
            // With one panel the page is a new tab beside the list.
            auto* Set = CPanelSet::Owner(Source);
            auto* Target = !Set ? nullptr : Set->Count() < 2 ? Source : Set->Target(Source);
            if (Target && !Target->isVisibleTo(main_)) Target = nullptr;
            const auto Place = [this, Set = QPointer<CPanelSet>(Set)] { return Set && source_ ? Set->DisplayName(source_) : QString{}; };
            view_ = new ComicDetailView(Session, Set ? Set->DisplayName(Source) : QString{});
            if (!Target || Target->OpenToolTab(view_, tr("만화 정보")) < 0) {
                delete view_;
                hc::ui::MessageDialog::information(main_, tr("만화 정보"), tr("반대 패널에 탭을 열 수 없습니다. 패널 아래에 엽니다."));
                show(OpenPlace::Below, Source, Paths, Session); return;
            }
            connect(Set, &CPanelSet::panelsChanged, view_, [this, Place, View = view_.data()] { if (View == view_) View->SetPlace(Place()); });
            // The panel which had the list is gone. The page stays with its books.
            connect(Set, &CPanelSet::panelRemoving, view_, [this](CmpPanel* Panel) { if (Panel == source_) source_ = nullptr; });
            connect(view_, &ComicDetailView::settingsRequested, this, &ComicUi::openServices);
            connect(view_, &ComicDetailView::rulesRequested, this, [this] { const auto Now = session_.lock(); if (Now && !Now->Selected().isEmpty()) editRules(TrialName(Now->Selected().front()), main_); });
            connect(view_, &ComicDetailView::editRequested, this, &ComicUi::editXml);
            connect(view_, &ComicDetailView::statusChanged, view_, [View = view_.data()] { if (auto* Panel = PanelOf(View); Panel && Panel->GetFocusView(Panel->CurrentTabIndex()) == View) Panel->UpdateStatus(); });
            connect(view_, &ComicDetailView::shown, &followTimer_, qOverload<>(&QTimer::start));
            connect(view_, &ComicDetailView::placeRequested, this, [this](OpenPlace Next) { if (auto Now = session_.lock(); Now && source_ && !Now->Selected().isEmpty()) show(Next, source_, Now->Selected(), Now); }, Qt::QueuedConnection);
            connect(view_, &QObject::destroyed, this, [this] { if (!bar_ && !view_) switch_->setEnabled(false); });
        }
        switch_->setEnabled(true);
        follow(Source);
        Session->Select(Paths);
        if (auto* View = view_.data()) {
            if (auto* Panel = PanelOf(View)) if (const int Index = Panel->ToolTab(View); Index >= 0) Panel->ShowTab(Index);
            if (Xml) View->ShowTab(ComicDetailView::Tab::Xml);
        }
        focusPlace();
    }
    void ComicUi::leave()
    {
        for (const auto& Link : std::exchange(panelLinks_, {})) disconnect(Link);
        for (const auto& Link : std::exchange(gridLinks_, {})) disconnect(Link);
        followTimer_.stop(); switch_->setEnabled(false);
        if (popup_) popup_->Leave();
        if (auto* Bar = bar_.data()) { bar_ = nullptr; Bar->Form()->Commit(); if (auto* Panel = PanelOf(Bar)) Panel->SetBottomPane(nullptr); Bar->deleteLater(); }
        if (auto* View = view_.data()) { view_ = nullptr; View->Release(); if (auto* Panel = PanelOf(View)) Panel->CloseToolTab(View); }
        source_ = nullptr; grid_ = nullptr;
    }
    void ComicUi::closeBar()
    {
        const auto Session = session_.lock();
        if (Session && !LeaveSession(main_, *Session)) return;
        auto* Source = source_.data();
        leave();
        if (Source) Source->SetFocusView(Source->CurrentTabIndex());
    }
    void ComicUi::focusPlace()
    {
        // The popup which was here before is still closing and gives the focus back to the list.
        QTimer::singleShot(0, this, [this] { QTimer::singleShot(0, this, [this] {
            if (bar_ || view_) host_->KeepFocus();
            if (bar_) bar_->FocusForm(); else if (view_ && view_->isVisible()) view_->EnsureKeyboardFocusOnView();
        }); });
    }
    bool ComicUi::RequestClose()
    {
        for (auto* Window : main_->findChildren<ComicBatchWindow*>()) if (Window->isVisible() && !Window->RequestClose()) return false;
        const auto Session = session_.lock();
        return !Session || LeaveSession(main_, *Session);
    }

    void ComicUi::follow(CmpPanel* Source)
    {
        if (source_ == Source && !panelLinks_.isEmpty()) return;
        for (const auto& Link : std::exchange(panelLinks_, {})) disconnect(Link);
        source_ = Source;
        // Another tab, another folder, a list which is ready again.
        panelLinks_ << connect(Source, &CmpPanel::sigNavigationStateChanged, this, [this] { bind(); followTimer_.start(); });
        bind();
    }
    void ComicUi::bind()
    {
        auto* Grid = FileGrid(source_);
        // The page covers the list of its own panel. It goes on with that list once it is back in front.
        if (Grid == grid_ || (!Grid && view_ && PanelOf(view_) == source_)) return;
        for (const auto& Link : std::exchange(gridLinks_, {})) disconnect(Link);
        grid_ = Grid;
        if (!Grid) return;
        for (const auto Signal : {&CGridView::sigPreviewSelectionChanged, &CGridView::sigSelectionIdentityChanged, &CGridView::sigThumbnailSelectionChanged})
            gridLinks_ << connect(Grid, Signal, &followTimer_, qOverload<>(&QTimer::start));
    }
    void ComicUi::followNow()
    {
        const auto Session = session_.lock();
        if (!Session || !grid_ || (!bar_ && !view_)) return;
        // A tab in the back reads nothing. It asks again once it is shown.
        if (!bar_ && !view_->isVisible()) return;
        const auto* Model = grid_->BaseModel();
        if (Session->Saving() || !Model || static_cast<const CFSModel*>(Model)->IsLoading()) { followTimer_.start(); return; }
        const auto Paths = BookPaths(grid_->ShellMenuPaths(grid_->CursorIndexForMenu()));
        if (Paths == Session->Selected()) return;
        if (bar_) bar_->Form()->Commit(); else view_->Commit();
        Session->Select(Paths);
    }

    void ComicUi::editXml(const QString& Path)
    {
        const auto Session = session_.lock();
        if (!Session) return;
        const auto Bytes = Session->Document(Path);
        if (!scratch_) scratch_ = std::make_unique<QTemporaryDir>(QDir::temp().filePath("hc-comic-XXXXXX"));
        const auto Folder = QStringLiteral("%1").arg(edited_.size() + 1);
        const auto File = scratch_->filePath(Folder + QStringLiteral("/ComicInfo.xml"));
        QFile Out(File);
        if (!scratch_->isValid() || !QDir(scratch_->path()).mkpath(Folder) || !Out.open(QIODevice::WriteOnly) || Out.write(Bytes) != Bytes.size()) {
            hc::ui::MessageDialog::warning(main_, tr("만화 정보"), tr("임시 파일을 만들 수 없어 편집기를 열지 못했습니다.")); return;
        }
        Out.close();
        edited_.insert(File, {Path, Bytes});
        if (!watcher_) {
            watcher_ = new QFileSystemWatcher(this);
            // A program can replace the file instead of writing into it; the folder tells that.
            connect(watcher_, &QFileSystemWatcher::fileChanged, &editTimer_, qOverload<>(&QTimer::start));
            connect(watcher_, &QFileSystemWatcher::directoryChanged, &editTimer_, qOverload<>(&QTimer::start));
        }
        watcher_->addPaths({File, QFileInfo(File).absolutePath()});
        host_->OpenEditor(File);
    }
    void ComicUi::readXml()
    {
        const auto Session = session_.lock();
        for (auto At = edited_.begin(); At != edited_.end(); ++At) {
            QFile File(At.key());
            if (!File.open(QIODevice::ReadOnly)) continue;
            const auto Bytes = File.readAll(); File.close();
            if (!watcher_->files().contains(At.key())) watcher_->addPath(At.key());
            if (Bytes == At->bytes_ || Bytes.isEmpty()) continue;
            const auto Name = QFileInfo(At->book_).fileName();
            // A save in the editor after the form closed has nowhere to go.
            if (!Session || !Session->Item(At->book_)) { host_->Message(tr("%1의 만화 정보 창이 닫혀 편집기에서 저장한 XML을 반영하지 않았습니다.").arg(Name)); At->bytes_ = Bytes; continue; }
            if (Session->Saving()) { editTimer_.start(); continue; }
            At->bytes_ = Bytes;
            ParseFailure Failure;
            if (Session->SetDocument(At->book_, Bytes, &Failure)) { host_->Message(tr("편집기에서 저장한 XML을 반영했습니다: %1").arg(Name)); continue; }
            host_->Message(Failure.line_ > 0 ? tr("%1: XML을 읽을 수 없습니다(%2번째 줄). 값은 바뀌지 않았습니다.").arg(Name).arg(Failure.line_) : tr("%1: XML을 읽을 수 없습니다. 값은 바뀌지 않았습니다.").arg(Name));
        }
    }

    void ComicUi::openPopup(CGridView* Grid, const QString& Path, std::shared_ptr<ComicSession> Session)
    {
        if (!Session) Session = begin();
        session_ = Session;
        auto* Popup = new ComicPopup(Session, Grid, Path);
        popup_ = Popup;
        const auto Move = [this, Grid = QPointer<CGridView>(Grid)](OpenPlace Where, const QString& Book, bool Xml) {
            auto Now = session_.lock();
            if (auto* Panel = Grid ? PanelOf(Grid) : nullptr; Panel && Now) show(Where, Panel, {Book}, Now, Xml);
        };
        connect(Popup, &ComicPopup::settingsRequested, this, &ComicUi::openServices);
        connect(Popup, &ComicPopup::placeRequested, this, [Move, Path](OpenPlace Where) { Move(Where, Path, false); }, Qt::QueuedConnection);
        connect(Popup, &ComicPopup::xmlRequested, this, [Move](const QString& Book) { Move(OpenPlace::Opposite, Book, true); }, Qt::QueuedConnection);
        connect(Popup, &ComicPopup::openRequested, this, [this, Session, Grid = QPointer<CGridView>(Grid)](const QString& Next) {
            // The popup of the last file is still closing.
            QTimer::singleShot(0, this, [this, Session, Grid, Next] { if (Grid) openPopup(Grid, Next, Session); });
        });
        Popup->show();
    }

    void ComicUi::run(Result<operations::PreparedJob> Job, const QString& Label, const QStringList& Paths, const QString& Success)
    {
        const auto Show = [this](const Error& Reason) {
            hc::ui::MessageDialog::warning(main_, tr("만화 정보"), ErrorLine(Reason));
        };
        if (!Job.HasValue()) { Show(Job.Failure()); return; }
        const auto Handle = host_->Submit(std::move(Job.Value()), Label, Paths, [Guard = QPointer<ComicUi>(this), Show, Paths, Success](const operations::JobResult& Result) {
            if (!Guard) return;
            QStringList Failed; std::optional<Error> First;
            for (const auto& Item : Result.items_) if (Item.status_ != operations::ItemOutcome::Status::Completed) {
                Failed << QFileInfo(QString::fromStdString(Item.item_)).fileName();
                if (!First) First = Item.error_;
            }
            if (!First && Result.snapshot_.error_) First = Result.snapshot_.error_;
            if (Failed.isEmpty() && !First) { Guard->host_->Message(Success); return; }
            if (Paths.size() == 1 && First) { Show(*First); return; }
            hc::ui::MessageDialog::warning(Guard->main_, tr("만화 정보"), tr("%1개 가운데 %2개를 바꾸지 못했습니다. %3").arg(Paths.size()).arg(Failed.size()).arg(First ? ErrorLine(*First) : QString{})
                + QStringLiteral("\n\n") + Failed.mid(0, 10).join('\n') + (Failed.size() > 10 ? QStringLiteral("\n…") : QString{}));
        }, true);
        if (!Handle.HasValue()) Show(Handle.Failure());
    }

    void ComicUi::Remove(const QStringList& Paths)
    {
        OperationContext Context; Context.stopToken_ = stop_.get_token(); host_->Prepare(Context);
        struct Found { QList<BookEdit> edits_; std::optional<Error> error_; };
        const bool KeepTime = ComicSettings::Load().keepTime_;
        Later<Found>(this, [Paths, Context, KeepTime] {
            Found Out; const auto Backend = MakeBookBackend();
            for (const auto& Path : Paths) {
                const auto Read = ReadBook(Path, Context, Backend);
                if (!Read.HasValue()) { if (!Out.error_) Out.error_ = Read.Failure(); continue; }
                const auto& Source = Read.Value();
                if (!Source.HasInfo() && Source.sidecar_.isEmpty()) continue;
                BookEdit Edit; Edit.path_ = Source.path_; Edit.revision_ = Source.revision_; Edit.infoEntry_ = Source.infoEntry_; Edit.before_ = Source.infoBytes_;
                Edit.sidecar_ = !Source.HasInfo(); Edit.keepTime_ = KeepTime;
                Out.edits_ << std::move(Edit);
            }
            return Out;
        }, [this](Found Out) {
            if (Out.edits_.isEmpty()) {
                hc::ui::MessageDialog::information(main_, tr("ComicInfo.xml 빼기"), Out.error_ ? ErrorLine(*Out.error_) : tr("선택한 파일에 ComicInfo.xml이 없습니다."));
                return;
            }
            const auto Settings = ComicSettings::Load();
            QStringList Books; for (const auto& Edit : std::as_const(Out.edits_)) Books << Edit.path_;
            auto Text = Books.size() == 1 ? tr("%1에서 ComicInfo.xml을 뺄까요?").arg(Subject(Books)) : tr("%1개 파일에서 ComicInfo.xml을 뺄까요?").arg(Books.size());
            Text += QStringLiteral("\n") + (Settings.keepDays_ ? tr("이전 정보는 %1일 동안 보관하며 ‘저장 되돌리기’로 되돌릴 수 있습니다.").arg(Settings.keepDays_) : tr("이전 정보는 보관하며 ‘저장 되돌리기’로 되돌릴 수 있습니다."));
            hc::ui::MessageDialog Ask(QMessageBox::Question, tr("ComicInfo.xml 빼기"), Text, QMessageBox::NoButton, main_);
            Ask.setTextFormat(Qt::PlainText);
            auto* Yes = Ask.addButton(tr("빼기"), QMessageBox::AcceptRole); Ask.addButton(tr("취소"), QMessageBox::RejectRole); Ask.setDefaultButton(Yes);
            Ask.exec();
            if (Ask.clickedButton() != Yes) return;
            SaveRequest Request; Request.edits_ = std::move(Out.edits_); Request.history_ = host_->History(); Request.keepDays_ = Settings.keepDays_;
            OperationContext Context; host_->Prepare(Context);
            run(PrepareComicSave(std::move(Request), Context), tr("ComicInfo.xml 빼기 · %1").arg(Subject(Books)), Books, tr("ComicInfo.xml을 뺐습니다: %1").arg(Subject(Books)));
        });
    }

    void ComicUi::Undo(const QStringList& Paths)
    {
        struct Found { QString run_; QList<HistoryRecord> records_; };
        Later<Found>(this, [Paths, Directory = host_->History()] {
            const auto Last = ComicHistory(Directory).Latest(Paths);
            return Found{Last.first, Last.second};
        }, [this](Found Out) {
            if (Out.records_.isEmpty()) {
                hc::ui::MessageDialog::information(main_, tr("저장 되돌리기"), tr("이 파일에 되돌릴 저장 기록이 없습니다."));
                return;
            }
            QStringList Books; QList<int> Sequences;
            for (const auto& Record : std::as_const(Out.records_)) { Books << Record.path_; Sequences << Record.sequence_; }
            const auto Time = QLocale().toString(QDateTime::fromMSecsSinceEpoch(Out.records_.front().time_), QStringLiteral("yyyy-MM-dd HH:mm"));
            auto Text = Books.size() == 1 ? tr("%1의 만화 정보를 %2에 저장하기 전으로 되돌릴까요?").arg(Subject(Books), Time) : tr("%1개 파일의 만화 정보를 %2에 저장하기 전으로 되돌릴까요?").arg(Books.size()).arg(Time);
            const bool Cover = std::ranges::any_of(Out.records_, [](const auto& Record) { return !Record.cover_.isEmpty(); });
            if (Cover) Text += QStringLiteral("\n") + tr("그때 넣은 표지도 뺍니다.");
            hc::ui::MessageDialog Ask(QMessageBox::Question, tr("저장 되돌리기"), Text, QMessageBox::NoButton, main_);
            Ask.setTextFormat(Qt::PlainText);
            auto* Yes = Ask.addButton(tr("되돌리기"), QMessageBox::AcceptRole); Ask.addButton(tr("취소"), QMessageBox::RejectRole); Ask.setDefaultButton(Yes);
            Ask.exec();
            if (Ask.clickedButton() != Yes) return;
            OperationContext Context; host_->Prepare(Context);
            run(PrepareComicUndo({host_->History(), Out.run_, Sequences, {}}, Context), tr("만화 정보 되돌리기 · %1").arg(Subject(Books)), Books, tr("만화 정보를 되돌렸습니다: %1").arg(Subject(Books)));
        });
    }
}
