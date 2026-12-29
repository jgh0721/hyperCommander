#include "stdafx.h"
#include "cmpPanelBooks.hpp"

/// UIs
#include "cmpPanel.hpp"
#include "dlgOpts.hpp"
#include "panelSet.hpp"
#include "panelTree.hpp"
#include "workspaceList.hpp"
#include "workspacePage.hpp"
#include "dlgMain.hpp"
#include "soloMode.hpp"
#include "previewFullscreen.hpp"
#include "UniqueLibs/books/ui/bookWidgets.hpp"
#include "Components/documentPage.hpp"
#include "bookBinding.hpp"

/// 고유 라이브러리
#include "UniqueLibs/document/bookChannel.hpp"
#include "UniqueLibs/commandUiBridge.hpp"
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/document/documentOpenController.hpp"
#include "UniqueLibs/qtViewerHost.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "UniqueLibs/passwords/passwordUi.hpp"
#include "UniqueLibs/commandUiConfig.hpp"
#include "UniqueLibs/comic/comicUi.hpp"
#include "UniqueLibs/recycle/recycleUi.hpp"
#include "commonLibs/document/documentFormatSupport.hpp"

/// 외부 라이브러리
#include <fmwidgets/PanelTabStrip.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <QPainter>
#include <QFileDialog>
#include <QScopeGuard>
#include <QListWidget>
#include <QPushButton>
#include <QLineEdit>
#include <QStackedLayout>

using namespace hc::books;
namespace B = hc::books::ui;
namespace K = hc::document::book;

namespace
{
    const QStringList Views{"cover","spine","list"}, Layouts{"both","shelfWide","readWide"}, Sorts{"recent","title","author","added","rating"};

    B::ShelfState Decode(const QJsonObject& Saved, const Settings& Default)
    {
        B::ShelfState State;
        const auto Pick = Saved["selection"].toObject();
        State.selection_ = {Pick["workId"].toString(),Pick["volumeId"].toString()};
        State.scroll_ = qMax(0,Saved["scroll"].toInt());
        State.treeVisible_ = Saved["treeVisible"].toBool(true);
        State.follow_ = Saved["follow"].toBool();
        State.grouped_ = Saved["grouped"].toBool(Default.grouped_);
        State.layout_ = Layout(qMax(0,int(Layouts.indexOf(Saved["layout"].toString()))));
        const int ViewIndex = Views.indexOf(Saved["view"].toString());
        State.view_ = ViewIndex < 0 ? Default.initialView_ : View(ViewIndex);
        const auto Query = Saved["query"].toObject();
        State.query_.category_ = Query["category"].toString("all");
        State.query_.text_ = Query["text"].toString();
        State.query_.sort_ = Sort(qMax(0,int(Sorts.indexOf(Query["sort"].toString()))));
        const auto Filters = Query["filters"].toObject();
        for (auto It = Filters.begin(); It != Filters.end(); ++It)
            for (const auto& Value : It.value().toArray()) if (Value.isString()) State.query_.filters_[It.key()].append(Value.toString());
        return State;
    }

    CmpPanel* OwnerOf(QWidget* Page)
    {
        for (auto* W = Page; W; W = W->parentWidget()) if (auto* P = qobject_cast<CmpPanel*>(W)) return P;
        return nullptr;
    }

    CmpPanel* Target(CmpPanel* Source)
    {
        auto* Set = CPanelSet::Owner(Source);
        if (!Set) return nullptr;
        if (auto* Other = Set->Target(Source)) return Other;
        auto* Into = Set->Split(Source,hc::workspace::Edge::Right);
        if (Into) {
            Set->Tree()->SetWidths(57,43);
            BookPanel::Restore(Into,{{"kind","books.info"}});
            Set->SetActive(Source);
        }
        return Into;
    }

    CommandUiBridge* Receiver(QWidget* Panel)
    {
        auto* Bridge = &CAppWindows::Ensure().Commands();
        return Bridge->For(Panel) ? Bridge : nullptr;
    }

    bool SamePath(const QString& A, const QString& B)
    {
        return QDir::fromNativeSeparators(A).compare(QDir::fromNativeSeparators(B),Qt::CaseInsensitive) == 0;
    }

    // found 뒤에는 반드시 finished가 온다. 없는 권은 finished만 오므로 한 곳에서 판정한다.
    void Find(QObject* Context, FindVolume Query, std::function<void(const Work&,const Volume*)> Done)
    {
        auto* Store = BookService::Instance().Store();
        const auto Id = Store->Submit(Query);
        if (!Id) { Done({},nullptr); return; }
        auto* Watch = new QObject(Context);
        auto Result = std::make_shared<Work>();
        QObject::connect(Store,&Library::found,Watch,[Id,Result](RequestId Request, Work Item) {
            if (Id == Request) *Result = std::move(Item);
        });
        QObject::connect(Store,&Library::finished,Watch,[Watch,Id,Query,Result,Done](RequestId Request,const QString& Error) {
            if (Id != Request) return;
            Watch->deleteLater();
            if (Error.isEmpty()) {
                for (const auto& V : std::as_const(Result->volumes_)) {
                    if (Query.volumeId_.isEmpty() ? SamePath(Query.path_,V.path_) : V.id_ == Query.volumeId_) {
                        Done(*Result,&V);
                        return;
                    }
                }
            }
            Done({},nullptr);
        });
    }

    void BookNotice(CmpPanel* Panel, const QString& Text)
    {
        if (auto* View = BookPanel::Current(Panel)) {
            View->fail(Text);
        } else if (auto* Page = Panel->Document()) {
            Page->setProperty("hc.book.notice",Text);
            Panel->UpdateStatus();
            QTimer::singleShot(5000,Page,[Page,Text] {
                if (Page->property("hc.book.notice") != Text) return;
                Page->setProperty("hc.book.notice",{});
                if (auto* Owner = OwnerOf(Page)) Owner->UpdateStatus();
            });
        } else Panel->SetPaneStatus(Text);
    }

    bool MatchesBookFile(const Volume& Part)
    {
        const QFileInfo Info(Part.path_);
        if (Part.modifiedMs_ <= 0 || Info.isSymLink() || Info.isJunction() ||
            Info.lastModified().toMSecsSinceEpoch() != Part.modifiedMs_) return false;
        if (Info.isFile()) return Info.size() == Part.bytes_;
        if (!Info.isDir() || SamePath(Part.path_,Part.folder_)) return false;

        // 폴더 책은 스캐너처럼 그림 용량을 합산한다. 다른 파일이나 하위 폴더까지 지우지 않는다.
        qint64 Bytes = 0;
        const auto Files = QDir(Part.path_).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
        for (const auto& File : Files) {
            if (!File.isFile() || File.isSymLink() || File.isJunction()) return false;
            if (!File.fileName().compare("ComicInfo.xml",Qt::CaseInsensitive)) continue;
            const auto Suffix = File.suffix().toLower().toStdString();
            const auto& Types = hc::document::ImageDocumentExtensions;
            if (File.fileName().startsWith('.') || std::ranges::find(Types,std::string_view(Suffix)) == Types.end()) return false;
            Bytes += File.size();
        }
        return Bytes > 0 && Bytes == Part.bytes_;
    }

    void CheckFile(CmpPanel* Source, const Volume& Part, std::function<void()> Proceed)
    {
        auto* Watch = new QFutureWatcher<bool>(Source);
        QObject::connect(Watch,&QFutureWatcher<bool>::finished,Source,[Watch,Source,Proceed] {
            Watch->deleteLater();
            if (Watch->result()) Proceed();
            else BookNotice(Source,QObject::tr("책 파일이 바뀌었거나 확인할 수 없어 삭제하지 않았습니다."));
        });
        Watch->setFuture(QtConcurrent::run([Part] { return MatchesBookFile(Part); }));
    }

    QList<CDocumentPage*> ReadersOf(const Volume& Part)
    {
        QList<CDocumentPage*> Pages;
        // 창을 옮기는 중이거나 닫기 취소를 기다리는 책도 파일을 쓰고 있을 수 있다.
        auto* App = CAppWindows::Existing();
        if (!App || !App->List()) return Pages;
        for (auto* Space : App->List()->LivePages()) {
            auto* Set = Space->Panels();
            if (!Set) continue;
            for (auto* Panel : Set->Shown()) for (int I = 0; I < Panel->TabCount(); ++I) {
                auto* Page = Panel->Document(I);
                if (Page && Page->book_ && (Page->book_->Part().id_ == Part.id_ ||
                    SamePath(Page->book_->Part().path_,Part.path_))) Pages.append(Page);
            }
        }
        return Pages;
    }

    // 뷰어가 닫힘을 알린 뒤에도 압축을 읽던 스레드가 파일을 쥐고 있을 수 있다.
    bool Released(const QString& Path)
    {
        const auto Native = QDir::toNativeSeparators(Path).toStdWString();
        const QDeadlineTimer Until(900);
        while (!Until.hasExpired()) {
            const auto File = CreateFileW(Native.c_str(),DELETE,FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
            if (File != INVALID_HANDLE_VALUE) { CloseHandle(File); return true; }
            if (GetLastError() != ERROR_SHARING_VIOLATION) break;
            QThread::msleep(25);
        }
        return false;
    }

    void CloseReaders(CmpPanel* Source, const Volume& Part, std::function<void()> Proceed)
    {
        const auto Refuse = [Source] {
            BookNotice(Source,QObject::tr("읽던 위치를 저장하거나 책을 닫을 수 없어 삭제하지 않았습니다. 책을 닫은 뒤 다시 시도하세요."));
        };
        const auto Pages = ReadersOf(Part);
        using Tab = hc::document::DocumentTab;
        struct Reader {
            QPointer<CDocumentPage> page_;
            QPointer<BookBinding> binding_;
            std::shared_ptr<const BookBinding::Save> save_;
            bool requested_ = false;
        };
        QList<Reader> Readers;
        for (auto* Page : Pages) {
            auto* Panel = OwnerOf(Page);
            if (!Panel || Panel->ToolTab(Page) < 0 || Page->Document()->HasChanges() ||
                Panel->DescribeTab(Panel->ToolTab(Page)).lock_ != hc::workspace::TabLockKind::None) return Refuse();
            Page->book_->Flush();
            Readers.append(Reader{Page,Page->book_,Page->book_->LastSave()});
        }
        auto* Wait = new QTimer(Source);
        QObject::connect(Wait,&QTimer::timeout,Wait,[Wait,Readers,Source,Part,Refuse,Proceed,Until=QDeadlineTimer(7000)]() mutable {
            const auto Abort = [&] { Wait->stop(); Wait->deleteLater(); Refuse(); };
            if (Until.hasExpired()) return Abort();
            bool Pending = false;
            for (auto& R : Readers) {
                if (R.save_->failed_) return Abort();
                if (R.save_->pending_) { Pending = true; continue; }
                auto* Page = R.page_.data();
                auto* Panel = Page ? OwnerOf(Page) : nullptr;
                if (!Panel || Panel->ToolTab(Page) < 0) continue;
                if (!R.binding_ || Page->book_ != R.binding_ || Page->Document()->HasChanges() ||
                    Panel->DescribeTab(Panel->ToolTab(Page)).lock_ != hc::workspace::TabLockKind::None) return Abort();
                Pending = true;
                auto* Doc = Page->Document();
                if (Doc->CurrentState() == Tab::State::Closed || Doc->Busy()) continue;
                if (R.requested_) { if (Doc->CloseRefused()) return Abort(); continue; }
                R.binding_->Flush();
                if (R.save_->pending_) continue;
                if (R.save_->failed_ || !Doc->CloseIfClean()) return Abort();
                R.requested_ = true;
            }
            if (Pending) return;
            Wait->stop();
            Wait->deleteLater();
            if (!ReadersOf(Part).isEmpty()) return Refuse();
            auto* Check = new QFutureWatcher<bool>(Source);
            QObject::connect(Check,&QFutureWatcher<bool>::finished,Source,[Check,Refuse,Proceed] {
                Check->deleteLater();
                if (!Check->result()) return Refuse();
                Proceed();
            });
            Check->setFuture(QtConcurrent::run([Path=Part.path_] { return Released(Path); }));
        });
        Wait->start(30);
    }

    void DropBook(CmpPanel* Source, const Volume& Part)
    {
        const auto Path = QDir::toNativeSeparators(Part.path_);
        auto Drop = [Source,Part] {
            auto* Bridge = Receiver(Source);
            if (!Bridge) return;
            auto* Store = BookService::Instance().Store();
            // 확인 창과 결과 알림은 책장이 있는 창에 뜬다.
            const CommandScope Scope(*Bridge,{Bridge->For(Source)});
            if (Bridge->Recycle()) Bridge->Recycle()->Drop(Source,{Part.path_},[Guard=QPointer<Library>(Store),Id=Part.id_] {
                if (Guard) Guard->Submit(Change{HideVolumes{{Id}}});
            },[Owner=QPointer<CmpPanel>(Source),Part](std::function<void()> Send) {
                if (!Owner) return;
                CloseReaders(Owner,Part,[Owner,Part,Send] {
                    Find(Owner,{Part.id_,{}},[Owner,Part,Send](const Work&,const Volume* Now) {
                        if (!Now || !SamePath(Now->path_,Part.path_) || Now->bytes_ != Part.bytes_ || Now->modifiedMs_ != Part.modifiedMs_) {
                            BookNotice(Owner,QObject::tr("책 파일이 바뀌었거나 확인할 수 없어 삭제하지 않았습니다."));
                            return;
                        }
                        CheckFile(Owner,Part,[Owner,Part,Send] {
                            if (ReadersOf(Part).isEmpty()) Send();
                            else BookNotice(Owner,QObject::tr("책이 다시 열려 삭제하지 않았습니다."));
                        });
                    });
                });
            });
        };
        // 휴지통을 쓸 수 없는 드라이브는 경로에 접근하지 않고 기존 안내를 보인다.
        if (Path.size() < 4 || Path[1] != ':' || GetDriveTypeW(Path.left(3).toStdWString().c_str()) != DRIVE_FIXED) Drop();
        else CheckFile(Source,Part,Drop);
    }

    void Reveal(CmpPanel* Panel, const QString& File)
    {
        auto* Set = CPanelSet::Owner(Panel);
        if (!Set || File.isEmpty()) return;
        auto* Into = Set->Target(Panel);
        if (!Into) Into = Panel;
        if (!Into->AddTabOrTell()) return;
        Set->SetActive(Into);
        Into->RevealFile(File);
    }

    void Changed(CmpPanel* Panel)
    {
        if (!Panel) return;
        emit Panel->sigDeferredWorkspaceSave();
        emit Panel->sigNavigationStateChanged();
        emit Panel->sigTitleChanged();
    }
}

QString BookPanel::Label(const QString& Kind)
{
    return Kind == "books.shelf" ? tr("책장") : Kind == "books.info" ? tr("책 정보") : QString{};
}

BookPanel* BookPanel::Current(const CmpPanel* Panel)
{
    if (!Panel || Panel->CurrentTabIndex() < 0) return nullptr;
    return Page(Panel->GetFocusView(Panel->CurrentTabIndex()));
}

QJsonObject BookPanel::Capture() const
{
    QJsonObject Saved{{"kind",Kind()},{"version",1}};
    auto Pick = selection_;
    if (shelf_) {
        const auto S = shelf_->Capture();
        Pick = S.selection_;
        QJsonObject Filters;
        for (auto It = S.query_.filters_.begin(); It != S.query_.filters_.end(); ++It)
            Filters[It.key()] = QJsonArray::fromStringList(It.value());
        Saved["query"] = QJsonObject{{"category",S.query_.category_},{"text",S.query_.text_},{"filters",Filters},{"sort",Sorts.value(int(S.query_.sort_))}};
        Saved["scroll"] = S.scroll_;
        Saved["view"] = Views.value(int(S.view_));
        Saved["layout"] = Layouts.value(int(S.layout_));
        Saved["treeVisible"] = S.treeVisible_;
        Saved["follow"] = S.follow_;
        Saved["grouped"] = S.grouped_;
    }
    Saved["selection"] = QJsonObject{{"workId",Pick.workId_},{"volumeId",Pick.volumeId_}};
    return Saved;
}

BookPanel::BookPanel(const QJsonObject& Saved) : service_(BookService::Instance())
{
    viewMode_ = VM_SYSTEM;
    auto* Rows = new QVBoxLayout(this);
    Rows->setContentsMargins(0,0,0,0);
    const auto State = Decode(Saved,service_.Current());
    selection_ = State.selection_;
    if (Saved["kind"] == "books.shelf") shelf_ = B::CreateShelfPage(this);
    else info_ = B::CreateBookInfoPage(this);
    setObjectName(Kind());
    B::BookPage* Body = shelf_ ? static_cast<B::BookPage*>(shelf_) : info_;
    Rows->addWidget(Body);
    setFocusProxy(Body);
    attach(Body);
    qApp->installEventFilter(this);
    connect(qApp,&QApplication::focusChanged,this,[this](QWidget* Old, QWidget* Now) {
        if (Now && isAncestorOf(Now) && (!Old || !isAncestorOf(Old))) emit sig_NotifyViewActivated();
    });
    connect(&service_,&BookService::failed,this,&BookPanel::fail);
    connect(&service_,&BookService::catalogChanged,this,&BookPanel::refresh);
    if (info_) { updateInfo(); return; }
    // 본체가 탭 줄에 배치 단추를 제공한다. 책장 안의 독립 실행용 줄은 접는다.
    for (auto* B : shelf_->findChildren<QAbstractButton*>())
        if (B->accessibleName() == tr("책장 넓게")) B->parentWidget()->setFixedWidth(0);
    resumeLast_ = Saved["resumeLast"].toBool();
    auto* Store = service_.Store();
    queryDelay_.setSingleShot(true);
    connect(&queryDelay_,&QTimer::timeout,this,[this] {
        if (query_) service_.Store()->Cancel(query_);
        query_ = service_.Store()->Submit(shelf_->Capture().query_);
    });
    connect(Store,&Library::listed,this,[this](RequestId Id, const Listing& Items) {
        if (query_ != Id || Items.revision_ < listing_.revision_) return;
        listing_ = Items;
        shelf_->SetListing(Items);
        const auto S = shelf_->Capture();
        if (!owner_ || Current(owner_) != this) return;
        Sync(owner_);
        if (resumeLast_) {
            resumeLast_ = false;
            Changed(owner_);
            for (const auto& Item : Items.continuing_) {
                const auto* V = Selected(Item);
                if (V && V->availability_ == hc::books::Availability::Ready && V->reading_.state_ == ReadState::Reading)
                    action(Action::Resume,{Item.id_,V->id_});
                break;
            }
        }
        if (auto* Set = CPanelSet::Owner(owner_))
            if (auto* Other = Set->Target(owner_)) ShowInfo(Other,S.selection_,false);
    });
    connect(Store,&Library::scanChanged,this,[this](RequestId Id, const ScanStatus& Status) {
        if (Id && !scans_.contains(Id) && !Status.running_ && !scans_.isEmpty()) return;
        if (Status.running_) scans_.insert(Id,Status);
        else scans_.remove(Id);
        shelf_->SetScanStatus(scans_.isEmpty() || Status.running_ ? Status : scans_.cbegin().value());
    });
    connect(&service_,&BookService::settingsChanged,this,[this] { shelf_->SetSettings(service_.Current()); refresh(); });
    connect(&service_,&BookService::suggestionsChanged,this,[this] { shelf_->SetSuggestions(service_.Suggestions()); });
    connect(shelf_,&Shelf::queryRequested,this,[this] {
        if (query_) service_.Store()->Cancel(std::exchange(query_,0));
        queryDelay_.start(70);
        Changed(owner_);
    });
    connect(shelf_,&Shelf::retryRequested,this,[this](const QString& Path) {
        for (const auto& F : service_.Current().folders_) if (Path == F.path_) scan({F});
    });
    connect(shelf_,&Shelf::previewRequested,this,[this](const hc::books::Folder& F) { scan({F,true}); });
    connect(shelf_,&Shelf::foldersRequested,this,&BookPanel::saveFolders);
    connect(shelf_,&Shelf::layoutRequested,this,&BookPanel::arrange);
    followDelay_.setSingleShot(true);
    connect(&followDelay_,&QTimer::timeout,this,[this] {
        if (!owner_ || Current(owner_) != this || !shelf_->Capture().follow_) return;
        auto* Set = CPanelSet::Owner(owner_);
        if (!Set || Set->Active() != owner_) return;
        auto* Item = Lookup(listing_,selection_.workId_,selection_.volumeId_);
        auto* Part = Item ? Selected(*Item,selection_.volumeId_) : nullptr;
        if (Part) Open(Target(owner_),*Item,*Part,true);
    });
    connect(shelf_,&Shelf::followChanged,this,[this](bool Enabled) {
        if (!Enabled && owner_) { followDelay_.stop(); followOff(owner_); }
        Changed(owner_);
    });
    shelf_->SetSettings(service_.Current());
    shelf_->Restore(State);
    shelf_->SetSuggestions(service_.Suggestions());
    refresh();
}

void BookPanel::attach(B::BookPage* Body)
{
    auto* Store = service_.Store();
    connect(Body,&B::BookPage::statusChanged,this,[this](const QString& Left, const QString& Right) {
        left_ = Left;
        right_ = Right;
        if (owner_ && Current(owner_) == this) owner_->UpdateStatus();
    });
    connect(Body,&B::BookPage::actionRequested,this,&BookPanel::action);
    connect(Body,&B::BookPage::changeRequested,this,[this](Change Value) { pending_.insert(service_.Write(std::move(Value))); });
    connect(Body,&B::BookPage::coverRequested,this,[Store](const Cover& Value) { Store->Submit(Value); });
    connect(Store,&Library::coverReady,Body,[Body](RequestId, const QString& Key, const QImage& Image) { Body->SetCover(Key,Image); });
    connect(Store,&Library::finished,this,[this](RequestId Id, const QString& Error) {
        const bool Scan = scans_.remove(Id);
        if (Scan && shelf_) shelf_->SetScanStatus(scans_.isEmpty() ? ScanStatus{} : scans_.cbegin().value());
        if (pending_.remove(Id)) {
            if (!Error.isEmpty()) refresh();
            return;
        }
        if (Id != query_ && !Scan) return;
        if (query_ == Id) query_ = 0;
        if (!Error.isEmpty() && Error != "cancelled") fail(Error);
    });
}

void BookPanel::fail(const QString& Message)
{
    if (!owner_ || Current(owner_) != this) return;
    notice_ = tr("서적 · %1").arg(Message);
    owner_->UpdateStatus();
    QTimer::singleShot(5000,this,[this,Text=notice_] {
        if (notice_ != Text) return;
        notice_.clear();
        if (owner_ && Current(owner_) == this) owner_->UpdateStatus();
    });
}

BookPanel::~BookPanel()
{
    if (query_ && BookService::Existing()) service_.Store()->Cancel(query_);
}

void BookPanel::scan(Scan Value)
{
    ScanStatus Status;
    Status.folder_ = Value.folder_.path_;
    Status.running_ = true;
    if (const auto Id = service_.Store()->Submit(std::move(Value))) scans_.insert(Id,Status);
}

void BookPanel::refresh()
{
    if (shelf_) queryDelay_.start(0);
    else updateInfo();
}

void BookPanel::updateInfo()
{
    const auto& Items = service_.Catalog();
    const auto* Item = Lookup(Items,selection_.workId_,selection_.volumeId_);
    info_->SetWork(Item ? *Item : Work{},selection_.volumeId_,Items.shelves_);
}

void BookPanel::saveFolders(QList<hc::books::Folder> Folders)
{
    auto Settings = service_.Current();
    for (const auto& F : Folders) {
        Settings.folders_.removeIf([&](const hc::books::Folder& Other) { return Other.path_.compare(F.path_,Qt::CaseInsensitive) == 0; });
        Settings.folders_.append(F);
    }
    QString Error;
    if (!service_.Save(Settings,Error)) fail(Error);
    else for (const auto& F : Folders) if (!F.automatic_) scan({F});
}

void BookPanel::addFolder(bool Network)
{
    hc::books::Folder Initial;
    if (Network) Initial.path_ = QStringLiteral("//");
    auto* Dialog = B::CreateFolderDialog(this,Initial);
    Dialog->setAttribute(Qt::WA_DeleteOnClose);
    auto* Store = service_.Store();
    auto Preview = std::make_shared<RequestId>(0);
    connect(Dialog,&B::FolderDialog::previewRequested,Dialog,[Preview,Store](const hc::books::Folder& F) {
        if (*Preview) Store->Cancel(*Preview);
        *Preview = Store->Submit(Scan{F,true});
    });
    connect(Store,&Library::scanChanged,Dialog,[Dialog,Preview](RequestId Id, const ScanStatus& Status) {
        if (Id == *Preview) Dialog->SetPreview(Status);
    });
    connect(Dialog,&QObject::destroyed,Store,[Preview,Store] { if (*Preview) Store->Cancel(*Preview); });
    connect(Dialog,&B::FolderDialog::folderAccepted,this,[this](const hc::books::Folder& F) { saveFolders({F}); });
    Dialog->open();
}

BookPanel::Shelf* BookPanel::searchShelf() const
{
    if (shelf_) return shelf_;
    auto* Set = owner_ ? CPanelSet::Owner(owner_) : nullptr;
    auto* Other = Set ? Current(Set->Target(owner_)) : nullptr;
    return Other ? Other->shelf_ : nullptr;
}

QString BookPanel::Search() const
{
    auto* Shelf = searchShelf();
    return Shelf ? Shelf->Capture().query_.text_ : QString{};
}

void BookPanel::SetSearch(const QString& Text)
{
    if (auto* Shelf = searchShelf()) Shelf->SetSearch(Text);
}

void BookPanel::EnsureKeyboardFocusOnView() const
{
    if (focusProxy()) focusProxy()->setFocus(Qt::OtherFocusReason);
}

bool BookPanel::eventFilter(QObject* Watched,QEvent* Event)
{
    if (Event->type() != QEvent::KeyPress && Event->type() != QEvent::ShortcutOverride) return false;
    auto* Widget = qobject_cast<QWidget*>(Watched);
    if (!Widget || !owner_ || !isVisible() || (Widget != this && !isAncestorOf(Widget))
        || Widget->window() != window() || qobject_cast<QLineEdit*>(Widget) || QApplication::activePopupWidget()) return false;
    auto* Key = static_cast<QKeyEvent*>(Event);
    auto* Commands = TyStCommandMgr::GetInstance();
    auto Id = hc::ui::ShortcutCommand(*Key,Commands->Retrieve());
    if (Id.isEmpty()) for (const auto& Name : {"book.previous","book.next","book.bookmark"})
        if (Key->keyCombination() == hc::defaults::AuxiliaryShortcut(Name)) Id = QStringLiteral("hc.") + Name;
    if (Key->key() == Qt::Key_Escape && !Search().isEmpty()) {
        if (Event->type() == QEvent::KeyPress) { SetSearch({}); Changed(owner_); }
        Event->accept();
        return true;
    }
    if (Id.isEmpty()) return false;
    const bool Open = Id == "hc.navigate.open";
    if (Open && qobject_cast<QAbstractButton*>(Widget)) {
        if (Event->type() == QEvent::KeyPress) static_cast<QAbstractButton*>(Widget)->click();
        Event->accept();
        return true;
    }
    if (!Id.startsWith("hc.book.") && Id != "hc.viewer.open" && Id != "hc.viewer.quick"
        && Id != "hc.file.edit" && Id != "hc.file.delete" && !Open) {
        // 파일 목록이 없으니 패널 · 탭 · 워크스페이스 키를 여기서 본체로 넘긴다. Tab은 책장 안의 단추를 돈다.
        if (Event->type() != QEvent::KeyPress || Key->key() == Qt::Key_Tab || !hc::ui::IsSystemViewGlobalCommand(Id)) return false;
        Commands->ProcessKeyPressEvent(owner_,Key,{});
        Event->accept();
        return true;
    }
    if (Event->type() == QEvent::KeyPress && !Key->isAutoRepeat()) Execute(owner_,Id);
    Event->accept();
    return true;
}

void BookPanel::Bind(CmpPanel* Panel)
{
    owner_ = Panel;
    QTimer::singleShot(0,this,[this] {
        if (!owner_ || Current(owner_) != this) return;
        Sync(owner_);
        if (!shelf_) return;
        const auto Layout = shelf_->Capture().layout_;
        if (Layout != hc::books::Layout::Both) arrange(Layout);
        else if (auto* Set = CPanelSet::Owner(owner_); Set && Set->Tree()->IsSideBySide()) {
            const auto Full = Set->Tree()->width()-Set->Tree()->HandleWidth();
            // 기본 57%에서 양쪽 패널의 여백 때문에 표지 한 열이 사라지지 않게 한다.
            if (Current(Set->Target(owner_)) && qAbs(owner_->width()-qRound(Full*.57)) <= 1 && !Current(Set->Target(owner_))->IsShelf()) arrange(Layout);
        }
    });
}

void BookPanel::Restore(CmpPanel* Panel, const QJsonObject& Saved)
{
    const auto Index = Panel->CurrentTabIndex();
    const auto State = Panel->vecTabStates.value(Index);
    if (!State || State->tool_ || State->QuickView || !IsBook(Saved["kind"].toString()) || Saved["version"].toInt(1) != 1) return;
    if (State->SystemView && !Panel->HideSystemView(Index)) return;
    auto* View = new BookPanel(Saved);
    State->SystemView = View;
    State->workspace_.view_["system"] = View->Capture();
    Panel->bindSystemView(View);
    Panel->replacePage(Index,View);
    Panel->applySystemTitle(Index);
    Sync(Panel);
    Panel->syncPanelChrome();
    Panel->UpdateStatus();
}

void BookPanel::arrange(Layout Value)
{
    if (!owner_) return;
    auto* Set = CPanelSet::Owner(owner_);
    if (!Set || !Set->Tree()->IsSideBySide()) return;
    auto* Main = qobject_cast<QMainUI*>(owner_->window());
    if (Main && Main->Solo() && CPanelSet::Of(owner_) == Set) {
        if (Value == Layout::ShelfWide) {
            Main->Solo()->ShowOnly(owner_);
            Sync(owner_);
            Changed(owner_);
            return;
        }
        if (Main->Solo()->Active()) Main->Solo()->ShowBoth();
    }
    auto* Tree = Set->Tree();
    const int Full = qMax(1,Tree->width()-Tree->HandleWidth());
    const int Width = Value == Layout::ReadWide ? 320 : qRound(Full*.57)+4;
    const bool Left = Set->At(0) == owner_;
    Tree->SetWidths(Left ? Width : Full-Width,Left ? Full-Width : Width);
    Sync(owner_);
    Changed(owner_);
}

void BookPanel::Sync(CmpPanel* Panel)
{
    auto* Set = CPanelSet::Owner(Panel);
    if (!Set) return;
    for (auto* Into : Set->Panels()) {
        auto* View = Current(Into);
        auto* Source = Current(Set->Target(Into));
        auto* Document = Into->Document();
        auto* ShelfPage = View && View->shelf_ && View->shelf_->Capture().layout_ == Layout::ShelfWide ? View->shelf_
            : Source && Source->shelf_ && Source->shelf_->Capture().layout_ != Layout::ShelfWide &&
            ((View && View->info_) || (Document && (Document->book_ || !Document->bookTitle_.isEmpty())) ||
            (Into->IsToolTab() && Into->retrieveFocusView() && Into->retrieveFocusView()->objectName().startsWith("books."))) ? Source->shelf_ : nullptr;
        const auto* Holder = View && View->Wide() ? View : Source;
        if (ShelfPage && Holder && Holder->listing_.works_.isEmpty() && Holder->service_.Current().folders_.isEmpty()) ShelfPage = nullptr;
        auto* Bar = Into->findChild<QWidget*>("hc.books.layout",Qt::FindDirectChildrenOnly);
        if (Bar && Bar->property("source").value<QObject*>() != ShelfPage) {
            Bar->setObjectName({});
            Bar->hide();
            Bar->deleteLater();
            Bar = nullptr;
        }
        auto* Row = Into->ui.verticalLayout->findChild<QHBoxLayout*>("hc.books.row",Qt::FindDirectChildrenOnly);
        if (!ShelfPage && Row && Into->tabs_) {
            const int Index = Into->ui.verticalLayout->indexOf(Row);
            Row->removeWidget(Into->tabs_);
            Into->ui.verticalLayout->removeItem(Row);
            delete Row;
            Into->ui.verticalLayout->insertWidget(Index,Into->tabs_);
        }
        if (Bar) Bar->setVisible(!Into->bare_);
        if (!ShelfPage || Bar || !Into->tabs_) continue;
        if (!Row) {
            Row = new QHBoxLayout;
            Row->setObjectName("hc.books.row");
            Row->setContentsMargins(0,0,0,0);
            Row->setSpacing(0);
            Into->ui.verticalLayout->removeWidget(Into->tabs_);
            Into->ui.verticalLayout->insertLayout(0,Row);
            Row->addWidget(Into->tabs_,1);
        }
        Bar = B::CreateLayoutBar(Into,ShelfPage);
        if (View && View->Wide()) {
            for (auto* Button : Bar->findChildren<QAbstractButton*>())
                if (Button->text() == tr("선택 따라가기") || Button->accessibleName() == tr("선택 따라가기")) Button->hide();
        }
        Bar->setObjectName("hc.books.layout");
        Bar->setProperty("source",QVariant::fromValue<QObject*>(ShelfPage));
        Row->addWidget(Bar);
        Bar->setVisible(!Into->bare_);
    }
}

void BookPanel::ShowInfo(CmpPanel* Panel, Selection Target, bool Activate)
{
    if (!Panel) return;
    for (int I = 0; I < Panel->TabCount(); ++I) {
        auto* Page = BookPanel::Page(Panel->vecTabStates[I]->SystemView);
        if (!Page && Panel->pendingSystemKind(I) == "books.info") {
            if (!Activate) continue;
            Panel->ActivateTab(I);
            Page = Current(Panel);
        }
        if (!Page || !Page->info_) continue;
        if (Activate) Panel->ActivateTab(I);
        Page->selection_ = Target;
        Page->updateInfo();
        return;
    }
    if (!Activate || !Panel->AddTabOrTell()) return;
    Restore(Panel,{{"kind","books.info"},{"selection",QJsonObject{{"workId",Target.workId_},{"volumeId",Target.volumeId_}}}});
}

void BookPanel::action(Action What, Selection TargetId)
{
    if (!owner_ || Current(owner_) != this) return;
    if (What == Action::AddFolder || What == Action::AddNetworkFolder) { addFolder(What == Action::AddNetworkFolder); return; }
    if (What == Action::CancelScan) { for (auto Id : scans_.keys()) if (Id) service_.Store()->Cancel(Id); return; }
    if (What == Action::Settings) { Request(owner_,What,{},{}); return; }
    if (TargetId.workId_.isEmpty() && TargetId.volumeId_.isEmpty()) TargetId = shelf_ ? shelf_->Capture().selection_ : selection_;
    const auto* Item = Lookup(shelf_ ? listing_ : service_.Catalog(),TargetId.workId_,TargetId.volumeId_);
    if (!Item) return;
    const auto* Part = Selected(*Item,TargetId.volumeId_);
    if (!Part) return;
    selection_ = {Item->id_,Part->id_};
    followDelay_.stop();
    if (What == Action::Preview) { followDelay_.start(150); return; }
    if (What == Action::Select) {
        ShowInfo(Target(owner_),selection_,true);
        if (auto* Set = CPanelSet::Owner(owner_)) Set->SetActive(owner_);
        Changed(owner_);
        return;
    }
    if (What == Action::Resume || What == Action::ReadPartial) {
        auto* Into = shelf_ ? Target(owner_) : owner_.data();
        if (Into) Open(Into,*Item,*Part,false,nullptr,What == Action::ReadPartial);
        return;
    }
    Request(owner_,What,*Item,*Part);
}

void BookPanel::Flush(CDocumentPage* Page)
{
    if (Page && Page->book_) Page->book_->Flush();
}

void BookPanel::BindDocument(CmpPanel* Panel, CDocumentPage* Page, const QJsonObject& View)
{
    if (Page->book_) return;
    const auto Id = View["hc.book.volumeId"].toString();
    if (Id.isEmpty()) return;
    Page->bookTitle_ = View["hc.book.title"].toString();
    const auto Path = QDir::fromNativeSeparators(QString::fromStdString(Page->Document()->Location().root_));
    const auto Finish = [Page,Path](const Work& Item,const Volume* V) {
        auto* Owner = OwnerOf(Page);
        if (!Owner || Page->book_ || Owner->ToolTab(Page) < 0) return;
        if (V && SamePath(Path,V->path_) && SamePath(Path,QString::fromStdString(Page->Document()->Location().root_))) {
            configure(Page,Item,*V,false);
        } else {
            Page->bookTitle_.clear();
            auto& Saved = Owner->vecTabStates[Owner->ToolTab(Page)]->workspace_.view_;
            for (const auto& Key : Saved.keys()) if (Key.startsWith("hc.book.")) Saved.remove(Key);
            emit Page->changed();
        }
        Changed(Owner);
    };
    Find(Page,{Id,{}},[Page,Path,Finish](const Work& Item,const Volume* V) {
        if (Page->book_) return;
        if (V && SamePath(Path,V->path_)) Finish(Item,V);
        else Find(Page,{{},Path},Finish);
    });
    Q_UNUSED(Panel);
}

void BookPanel::configure(CDocumentPage* Page, Work Item, Volume Part, bool Preview)
{
    if (Page->book_) { Page->book_->Stop(); delete Page->book_; }
    auto* Binding = new BookBinding(BookService::Instance(),Item,Part,Preview,Page);
    Page->book_ = Binding;
    Page->setProperty("hc.book.id",Part.id_);
    Page->setProperty("hc.book.preview",Preview);
    Page->bookTitle_ = BookTitle(Item,Part);
    auto* Tab = Page->Document();
    Tab->setProperty("hc.book.size",Part.bytes_ > 0 ? B::sizeText(Part.bytes_) : QString{});
    connect(Tab,&hc::document::DocumentTab::changed,Binding,[Page,Tab] {
        const auto Request = Tab->property("hc.book.hostRequest").toJsonObject();
        if (Request.isEmpty() || Page->property("hc.book.handled").toJsonObject() == Request) return;
        Page->setProperty("hc.book.handled",Request);
        auto* Owner = OwnerOf(Page);
        auto* Main = Owner ? qobject_cast<QMainUI*>(Owner->window()) : nullptr;
        if (!Main || !Main->Solo() || Owner->Document() != Page || !Page->isVisible()) return;
        auto& Mode = Main->Solo()->Fullscreen();
        if (Mode.Active() != Request["enter"].toBool()) Mode.Toggle();
    },Qt::QueuedConnection);
    Binding->send_ = [Tab,Page](QJsonObject Config) {
        Page->bookTitle_ = Config[K::Title].toString();
        Tab->ConfigureBook(std::move(Config));
        emit Page->changed();
    };
    Binding->acknowledge_ = [Tab](QString Token, int Seq) { Tab->AcknowledgeBook(Token,Seq); };
    Binding->saved_ = [Page] {
        if (auto* Owner = OwnerOf(Page); Owner && Owner->ToolTab(Page) >= 0) {
            Page->Capture(Owner->vecTabStates[Owner->ToolTab(Page)]->workspace_);
            emit Owner->sigDeferredWorkspaceSave();
        }
    };
    Binding->failed_ = [Page](const QString& Error) { if (auto* Owner = OwnerOf(Page)) BookNotice(Owner,Error); };
    Binding->command_ = [Page,Binding](QString Id) {
        // 수신과 실행 사이에도 탭을 바꿀 수 있다. ACK를 보낸 뒤에만 모달 명령을 실행한다.
        const auto Active = [Page,Binding]() -> CommandUiBridge* {
            auto* Owner = OwnerOf(Page);
            auto* Set = Owner ? CPanelSet::Owner(Owner) : nullptr;
            if (!Set || Set != CPanelSet::Of(Owner) || Set->Active() != Owner || Owner->Document() != Page ||
                !Page->isVisible() || Page->book_ != Binding || QApplication::activeModalWidget() ||
                QApplication::activePopupWidget() || (!Page->window()->isActiveWindow() && !Page->Document()->HasInputFocus())) return nullptr;
            return Receiver(Owner);
        };
        if (!Active()) return;
        QTimer::singleShot(0,Binding,[Active,Id,Page,Binding] {
            if (!Binding->AllowsCommand(Id)) return;
            if (auto* Bridge = Active()) {
                if (auto* Action = Bridge->For(Page)->Action(Id); Action && !Action->isEnabled()) return;
                Bridge->ExecuteFrom(Page,Id);
            }
        });
    };
    Binding->action_ = [Page,Binding](QString Action, int Direction) {
        // ACK도 문서 명령이다. 호스트가 확인하기 전에는 CloseIfClean이 바쁜 탭의 교체를 거절한다.
        auto* Pending = new QTimer(Binding);
        Pending->setSingleShot(true);
        connect(Page->Document(),&hc::document::DocumentTab::bookReleased,Pending,[Pending] {
            Pending->stop();
            Pending->deleteLater();
        });
        connect(Pending,&QTimer::timeout,Binding,[Page,Binding,Action,Direction,Pending,Until=QDeadlineTimer(5000)] {
            auto* Owner = OwnerOf(Page);
            if (!Owner || Owner->ToolTab(Page) < 0 || Page->book_ != Binding) { Pending->deleteLater(); return; }
            if ((Action == K::StepAction || Action == K::RetryAction) && Page->Document()->Busy()) {
                if (!Until.hasExpired()) { Pending->start(30); return; }
                Owner->SetPaneStatus(tr("문서가 사용 중입니다. 잠시 후 다시 시도하세요."));
                Pending->deleteLater();
                return;
            }
            Pending->deleteLater();
            const auto& Item = Binding->Item();
            const auto& Part = Binding->Part();
            if (Action == K::StepAction && (Direction == 1 || Direction == -1)) {
                for (int I = 0; I < Item.volumes_.size(); ++I) if (Item.volumes_.at(I).id_ == Part.id_) {
                    if (I+Direction >= 0 && I+Direction < Item.volumes_.size())
                        Open(Owner,Item,Item.volumes_.at(I+Direction),false,Page);
                    break;
                }
            } else if (Action == K::ShelfAction) {
                ShowInfo(Owner,{Item.id_,Part.id_},true);
                if (auto* Set = CPanelSet::Owner(Owner))
                    if (auto* Other = Set->Target(Owner); Other && Current(Other)) {
                        Set->SetActive(Other);
                        Other->SetFocusView(Other->CurrentTabIndex());
                    }
            } else if (Action == K::FolderAction) Request(Owner,B::Action::OpenFolder,Item,Part);
            else if (Action == K::RetryAction) Open(Owner,Item,Part,false,Page,true);
            else if (Action == K::LocateAction) Request(Owner,B::Action::Locate,Item,Part);
            else if (Action == K::RemoveAction) BookService::Instance().Store()->Submit(Change{HideVolumes{{Part.id_}}});
        });
        Pending->start(0);
    };
    connect(Tab,&hc::document::DocumentTab::bookChanged,Binding,&BookBinding::Receive);
    connect(Tab,&hc::document::DocumentTab::bookReleased,Binding,[Binding](bool Closed) {
        if (Closed) Binding->Stop(); else Binding->Restart();
    });
    connect(&BookService::Instance(),&BookService::flushing,Binding,[Binding,Tab] {
        if (!Tab->Running()) return;
        const auto Documents = Tab->Details().documentState_["documents"].toArray();
        if (Documents.size() != 1) return;
        Binding->Receive(Documents.first()["view"].toObject()[K::Book].toObject());
        Binding->Flush();
    });
    Binding->Configure();
}

void BookPanel::followOff(CmpPanel* Panel)
{
    auto* Set = CPanelSet::Owner(Panel);
    auto* Into = Set ? Set->Target(Panel) : nullptr;
    if (!Into) return;
    const bool Keep = Set->Active() == Panel;
    for (int I = Into->TabCount()-1; I >= 0; --I) {
        auto* Page = Into->GetFocusView(I);
        if (!Page || !Page->property("hc.book.preview").toBool()) continue;
        if (auto* Doc = Into->Document(I)) Doc->Document()->DiscardBookPreview();
        Into->CloseToolTab(Page);
    }
    if (Keep) {
        Set->SetActive(Panel);
        Panel->SetFocusView(Panel->CurrentTabIndex());
    }
}

int BookPanel::install(CmpPanel* Into, CViewT* Page, const QString& Title, CViewT* Replace)
{
    const int Index = Into->ToolTab(Replace);
    if (Index < 0) return Into->OpenToolTab(Page,Title);
    auto State = Into->vecTabStates[Index];
    State->QuickView = Page;
    State->workspace_.view_ = {};
    State->workspace_.provider_ = {};
    Into->replacePage(Index,Page);
    Into->ui.tabWidget->setTabText(Index,Title);
    Into->ui.tabWidget->setTabToolTip(Index,Title);
    connect(Page,&CViewT::sig_NotifyViewActivated,Into,&CmpPanel::sig_NotifyPanelActivated);
    Replace->deleteLater();
    Into->ActivateTab(Index);
    return Index;
}

void BookPanel::Open(CmpPanel* Into, Work Item, Volume Part, bool Preview, CDocumentPage* Replace, bool Partial)
{
    if (!Into || Part.id_.isEmpty()) return;
    auto* Set = CPanelSet::Owner(Into);
    auto* Main = qobject_cast<QMainUI*>(Into->window());
    if (!Set || !Main) return;
    const auto KeepFocus = qScopeGuard([Set,From=QPointer<CmpPanel>(Set->Active()),Preview] {
        if (!Preview || !From || CPanelSet::Owner(From) != Set) return;
        Set->SetActive(From);
        From->SetFocusView(From->CurrentTabIndex());
    });
    CViewT* Slot = Replace;
    if (!Replace) for (int I = 0; I < Into->TabCount(); ++I) {
        auto* Old = Into->GetFocusView(I);
        if (!Old || !Old->property("hc.book.preview").toBool()) continue;
        if (Old->property("hc.book.id").toString() == Part.id_ && !Partial) {
            Into->ActivateTab(I);
            if (!Preview) {
                if (auto* Doc = Into->Document(I); Doc && Doc->Document()->HasChanges()) return;
                Old->setProperty("hc.book.preview",false);
                if (auto* Doc = Into->Document(I)) configure(Doc,Item,Part,false);
                Set->SetActive(Into);
                if (auto* Doc = Into->Document(I)) Doc->EnsureKeyboardFocusOnView();
                else Into->SetFocusView(I);
                Changed(Into);
            }
            return;
        }
        if (auto* Doc = Into->Document(I); Doc && !Doc->Document()->DiscardBookPreview()) {
            // 편집이 시작된 탭은 남긴다.
            if (!Doc->Dirty()) return;
            configure(Doc,Doc->book_->Item(),Doc->book_->Part(),false);
        } else Slot = Old;
        break;
    }
    using namespace hc::storage;
    const auto Path = QDir::toNativeSeparators(Part.path_);
    const Locator At{Path.startsWith("\\\\") ? LocatorKind::Smb : LocatorKind::Local,Path.toStdString()};
    const auto Promote = [&](CmpPanel* Owner) {
        auto* Doc = Owner ? Owner->Document() : nullptr;
        if (!Doc || !hc::workspace::SamePlace(Doc->Document()->Location(),At) || Doc->Document()->HasChanges()) return;
        if (Doc->book_ && Doc->book_->Part().id_ != Part.id_) return;
        if (!Doc->book_ || Doc->book_->Preview()) {
            configure(Doc,Item,Part,false);
            Changed(Owner);
        }
        Doc->EnsureKeyboardFocusOnView();
    };
    const bool Retry = Replace && Replace->Document()->Location() == At;
    const bool Closed = Replace && Replace->CurrentState() == CDocumentPage::State::Closed;
    hc::workspace::TabState Existing;
    Existing.provider_ = "hc.document";
    Existing.location_ = At;
    if (!Retry && !Closed) {
        // 따라가는 중에는 다른 워크스페이스로 전환하지 않는다.
        for (int I = 0; I < Into->TabCount(); ++I) {
            auto* Doc = Into->Document(I);
            if (!Doc || Doc == Slot || Doc->Document()->Location() != At) continue;
            Into->ActivateTab(I);
            if (Slot && Slot != Replace) Into->CloseToolTab(Slot);
            emit Into->sigTitleChanged();
            if (!Preview) { Set->SetActive(Into); Promote(Into); }
            return;
        }
        if (!Preview && CmpPanel::ShowExistingDocument(Main,Existing)) {
            if (auto* Active = CPanelSet::Of(Main)) Promote(Active->Active());
            if (Slot && Slot != Replace) Into->CloseToolTab(Slot);
            return;
        }
    }
    if (!Preview && !Partial && Part.availability_ == hc::books::Availability::Locked &&
        hc::passwords::TryAutomaticArchivePassword(Path.toStdString(),1,{})) Partial = true;
    if (!Partial && Part.availability_ != hc::books::Availability::Ready) {
        error(Into,Item,Part,Preview,Replace ? nullptr : Slot);
        return;
    }
    if (Replace && !Closed) {
        Flush(Replace);
        if (!Replace->Document()->CloseIfClean()) return;
        Replace->nextBook_ = [Replace,Item,Part,Partial] {
            auto* Owner = OwnerOf(Replace);
            if (!Owner || Owner->ToolTab(Replace) < 0) return false;
            Open(Owner,Item,Part,false,Replace,Partial);
            return Owner->ToolTab(Replace) < 0;
        };
        return;
    }
    auto* Tabs = Into->bookDocuments();
    bool Found = false;
    auto* Page = Tabs ? CDocumentPage::Open(*Tabs,At,{},Into,&Found) : nullptr;
    if (!Page || Found) {
        Into->SetPaneStatus(tr("책을 열 수 없습니다."));
        return;
    }
    configure(Page,Item,Part,Preview);
    const int Index = install(Into,Page,Page->Header(),Slot);
    if (Index < 0) { delete Page; return; }
    Into->bindDocument(Page);
    if (Main->Solo() && Main->Solo()->IsHidden(Into)) Main->Solo()->ShowBoth();
    if (!Preview) {
        Set->SetActive(Into);
        Page->EnsureKeyboardFocusOnView();
    }
    Into->syncPanelChrome();
    Sync(Into);
    Changed(Into);
}

namespace
{
    class BookIssue final : public CViewT
    {
    public:
        explicit BookIssue(const Work& Item, const Volume& Part) {
            setObjectName("books.error");
            viewMode_ = VM_DETAIL;
            auto* Rows = new QVBoxLayout(this);
            Rows->setContentsMargins(0,0,0,0);
            body_ = B::CreateErrorPage(this,Item.id_,Part);
            Rows->addWidget(body_);
            setFocusProxy(body_);
        }
        B::ErrorPage* body_;
    };

    void Separate(CmpPanel* Source, const Volume& Part)
    {
        using namespace hc::storage;
        const auto Path = QDir::toNativeSeparators(Part.path_);
        const Locator At{Path.startsWith("\\\\") ? LocatorKind::Smb : LocatorKind::Local,Path.toStdString()};
        using Input = std::shared_ptr<IContentSource>;
        auto* Watch = new QFutureWatcher<Input>(Source);
        QObject::connect(Watch,&QFutureWatcher<Input>::finished,Source,[Watch,Source] {
            Watch->deleteLater();
            auto* Bridge = Receiver(Source);
            const auto Catalog = hc::document::SharedHandlerCatalog(hc::settings::AppSettings());
            const auto Viewer = Catalog->targets_.find("builtin.hyperviewer");
            if (!Watch->result() || !Bridge || Viewer == Catalog->targets_.end() || !Viewer->second.descriptor_.available_
                || !Bridge->Viewers()->OpenPlugin(Viewer->second.plugin_,{{Watch->result()}},QObject::tr("따로 보기")))
                Source->SetPaneStatus(QObject::tr("책을 따로 열 수 없습니다."));
        });
        Watch->setFuture(QtConcurrent::run([At]() -> Input {
            auto Provider = MakeNativeReadProvider(At.kind_);
            auto Entry = Provider->Resolve(At,{}).get();
            if (!Entry.HasValue()) return {};
            return std::make_shared<ProviderContentSource>(Provider,Entry.Value());
        }));
    }
}

void BookPanel::error(CmpPanel* Into, Work Item, Volume Part, bool Preview, CViewT* Replace)
{
    auto* Issue = new BookIssue(Item,Part);
    auto* Body = Issue->body_;
    Issue->setProperty("hc.book.id",Part.id_);
    Issue->setProperty("hc.book.preview",Preview);
    if (install(Into,Issue,BookTitle(Item,Part),Replace) < 0) { delete Issue; return; }
    auto& View = Into->vecTabStates[Into->ToolTab(Issue)]->workspace_.view_;
    View["hc.book.kind"] = int(Part.kind_);
    View["hc.book.title"] = BookTitle(Item,Part);
    if (!Part.metadata_.number_.isEmpty()) View["hc.book.caption"] = BookCaption(BookTitle(Item,Part),Part);
    View["hc.book.volumeId"] = Part.id_;
    Into->syncPanelChrome();
    auto* Store = BookService::Instance().Store();
    emit Into->sigTitleChanged();
    connect(Body,&B::ErrorPage::unlockRequested,Issue,[Issue,Item,Part](Selection, const QString& Password, bool Save) {
        auto* Panel = OwnerOf(Issue);
        if (!Panel) return;
        auto* Lease = new QObject(Issue);
        if (!hc::passwords::UseArchivePassword(Part.path_,Password,Save,Issue,Lease)) { delete Lease; return; }
        Open(Panel,Item,Part,false,nullptr,true);
        if (auto* Doc = Panel->Document(); Doc && Doc->book_ && Doc->book_->Part().id_ == Part.id_) {
            Lease->setParent(Doc);
            Panel->CloseToolTab(Issue);
        }
    },Qt::DirectConnection);
    connect(Body,&B::BookPage::changeRequested,Issue,[](Change Value) { BookService::Instance().Write(std::move(Value)); });
    connect(Body,&B::BookPage::actionRequested,Issue,[Issue,Item,Part](Action What, Selection) {
        if (auto* Panel = OwnerOf(Issue)) {
            Request(Panel,What,Item,Part);
            if (What == Action::ReadPartial || What == Action::Retry) Panel->CloseToolTab(Issue);
        }
    });
    connect(Body,&B::BookPage::coverRequested,Issue,[Store](Cover Value) { Store->Submit(Value); });
    connect(Store,&Library::coverReady,Body,[Body](RequestId, const QString& Key, const QImage& Image) { Body->SetCover(Key,Image); });
    connect(&BookService::Instance(),&BookService::catalogChanged,Issue,[Issue,Part] {
        const auto* Item = Lookup(BookService::Instance().Catalog(),{},Part.id_);
        if (!Item || Selected(*Item,Part.id_)->availability_ == hc::books::Availability::Ready)
            if (auto* Panel = OwnerOf(Issue)) Panel->CloseToolTab(Issue);
    });
    Sync(Into);
}

void BookPanel::Request(CmpPanel* Source, Action What, Work Item, Volume Part)
{
    if (!Source) return;
    if (What == Action::Settings) {
        QMainOpts Dialog(Source->window());
        Dialog.ShowSearchPage("books");
        Dialog.exec();
        return;
    }
    auto& Service = BookService::Instance();
    auto* Store = Service.Store();
    if (What == Action::OpenFolder || What == Action::Separate || What == Action::DeleteFile || What == Action::Edit) {
        if (Part.id_.isEmpty()) return;
        Find(Source,{Part.id_,{}},[Source,What](const Work&,const Volume* Current) {
            if (!Current || Current->path_.isEmpty()) {
                BookNotice(Source,tr("책의 현재 위치를 확인할 수 없습니다."));
                return;
            }
            if (What == Action::OpenFolder) Reveal(Source,Current->path_);
            else if (What == Action::Separate) Separate(Source,*Current);
            else if (What == Action::DeleteFile) DropBook(Source,*Current);
            else edit(Source,*Current);
        });
        return;
    }
    if (What == Action::Retry || What == Action::ReadPartial) Open(Source,Item,Part,false,nullptr,true);
    else if (What == Action::Locate || What == Action::ChooseFile) {
        QString Path;
        if (What == Action::ChooseFile) {
            Path = QFileDialog::getOpenFileName(Source,tr("파일 고르기"));
            if (Path.isEmpty()) return;
        }
        const auto Id = Store->Submit(Change{Relocate{Part.id_,Path}});
        auto* Watch = new QObject(Source);
        connect(Store,&Library::finished,Watch,[Id,Source,Watch](RequestId Done, const QString& Error) {
            if (Id != Done) return;
            Watch->deleteLater();
            if (!Error.isEmpty()) Source->SetPaneStatus(tr("책을 찾을 수 없습니다. %1").arg(Error));
        });
    }
}

void BookPanel::edit(CmpPanel* Source, const Volume& Part)
{
    auto* Bridge = Receiver(Source);
    if (!Bridge || Source->CurrentTabIndex() < 0) return;
    auto& Service = BookService::Instance();
    if (Part.kind_ == hc::books::Kind::Comic || Part.kind_ == hc::books::Kind::Webtoon) {
        auto* Grid = qobject_cast<CGridView*>(Source->vecTabStates[Source->CurrentTabIndex()]->View);
        const CommandScope Scope(*Bridge,{Bridge->For(Source)});
        Bridge->Comics()->EditBook(Grid,Part.path_,[Part] {
            auto& Service = BookService::Instance();
            for (const auto& F : Service.Current().folders_) if (F.path_ == Part.folder_)
                Service.Store()->Submit(Scan{F,false,Part.id_});
        });
    } else {
        auto Genres = Service.Catalog().facets_.value("genre").keys();
        for (const auto& W : Service.Catalog().works_) Genres.append(W.metadata_.genres_);
        Genres.removeDuplicates();
        Genres.sort(Qt::CaseInsensitive);
        auto* Dialog = B::CreateMetadataDialog(Source,Part,Genres);
        connect(Dialog,&B::MetadataDialog::changeRequested,&Service,[&Service,Owner=QPointer<CmpPanel>(Source)](Change Value) {
            const auto Id = Service.Write(std::move(Value));
            auto* Watch = new QObject(&Service);
            connect(Service.Store(),&Library::finished,Watch,[Watch,Id,Owner](RequestId Done,const QString& Error) {
                if (Id != Done) return;
                Watch->deleteLater();
                if (Owner && !Error.isEmpty()) BookNotice(Owner,tr("책 정보를 저장하지 못했습니다. %1").arg(Error));
            });
        });
        Dialog->open();
    }
}

bool BookPanel::Active(const CmpPanel* Panel)
{
    if (Current(Panel)) return true;
    if (!Panel || Panel->CurrentTabIndex() < 0) return false;
    auto* View = Panel->GetFocusView(Panel->CurrentTabIndex());
    return (View && View->objectName() == "books.error") || (Panel->Document() && !Panel->Document()->bookTitle_.isEmpty());
}

CmpPanel* BookPanel::Reader(CmpPanel* Panel)
{
    if (!Active(Panel)) return nullptr;
    if (Panel->Document() && Panel->Document()->book_) return Panel;
    auto* Set = CPanelSet::Owner(Panel);
    auto* Other = Set ? Set->Target(Panel) : nullptr;
    return Other && Other->Document() && Other->Document()->book_ ? Other : nullptr;
}

bool BookPanel::Wide() const
{
    return shelf_ && shelf_->Capture().layout_ == Layout::ShelfWide;
}

QString BookPanel::Category() const
{
    auto* Shelf = searchShelf();
    if (!Shelf || (service_.Current().folders_.isEmpty() && service_.Catalog().works_.isEmpty())) return tr("책장");
    const auto Key = Shelf->Capture().query_.category_;
    if (auto* Tree = Shelf->findChild<QListWidget*>("bookTree"))
        for (int I = 0; I < Tree->count(); ++I)
            if (Tree->item(I)->data(Qt::UserRole+1) == Key) return Tree->item(I)->text();
    return Key.contains(':') ? Key.section(':',1) : tr("모든 책");
}

QIcon BookPanel::Icon(const QJsonObject& View, const QWidget* Context)
{
    return View.contains("hc.book.volumeId") ? B::KindIcon(hc::books::Kind(qBound(0,View["hc.book.kind"].toInt(),3)),Context)
        : B::ShelfIcon(Context);
}

bool BookPanel::Blocked(CmpPanel* Panel, const QString& Id)
{
    return ((Id.startsWith("hc.book.") || (Active(Panel) && (Id == "hc.viewer.fullscreen" ||
        Id == "hc.panel.toggleSolo" || Id == "hc.viewer.quick"))) && !enabled(Panel,Id)) ||
        (Active(Panel) && !Panel->Document() && !Id.startsWith("hc.book.") && !hc::ui::IsSystemViewGlobalCommand(Id));
}

bool BookPanel::enabled(CmpPanel* Panel, const QString& Id)
{
    if (Id == "hc.book.open" || Id == "hc.book.settings") return true;
    if (!Active(Panel)) return false;
    auto* Into = Reader(Panel);
    if (Id == "hc.book.bookmark") return Into && Into->Document()->book_->Part().kind_ != hc::books::Kind::Pdf;
    if (Id == "hc.viewer.fullscreen" || Id == "hc.panel.toggleSolo" ||
        Id == "hc.book.previous" || Id == "hc.book.next") return Into != nullptr;
    auto* View = Current(Panel);
    if (!View || !View->shelf_) {
        auto* Set = CPanelSet::Owner(Panel);
        if (auto* Other = Set ? Current(Set->Target(Panel)) : nullptr; Other && Other->shelf_) View = Other;
    }
    if (Id == "hc.viewer.quick" || Id == "hc.book.follow") return View && View->shelf_ && !View->listing_.works_.isEmpty();
    if (Panel == Into && Id != "hc.book.resume" && Id != "hc.navigate.open") return true;
    if (!View) return false;
    auto Target = View->shelf_ ? View->shelf_->Capture().selection_ : View->selection_;
    return Lookup(View->shelf_ ? View->listing_ : View->service_.Catalog(),Target.workId_,Target.volumeId_) != nullptr;
}

bool BookPanel::Execute(CmpPanel* Panel, const QString& Id)
{
    if (!Panel) return false;
    if (Id == "hc.book.open") {
        if (Panel->AddTabOrTell()) {
            Restore(Panel,{{"kind","books.shelf"}});
            Panel->SetFocusView(Panel->CurrentTabIndex());
            ShowInfo(Target(Panel),{},true);
            Changed(Panel);
        }
        return true;
    }
    if (Id == "hc.book.settings") { Request(Panel,Action::Settings,{},{}); return true; }
    if (!Active(Panel)) return false;
    auto* Set = CPanelSet::Owner(Panel);
    auto* View = Current(Panel);
    auto* Other = Set ? Current(Set->Target(Panel)) : nullptr;
    auto* Shelf = View && View->shelf_ ? View : Other && Other->shelf_ ? Other : nullptr;
    auto* Into = Reader(Panel);
    auto* Binding = Into == Panel ? Panel->Document()->book_ : nullptr;
    if (Id == "hc.navigate.refresh" || Id == "hc.navigate.forceRefresh") {
        if (!View) return false;
        for (const auto& F : View->service_.Current().folders_) View->scan({F});
        return true;
    }
    if (!enabled(Panel,Id)) return false;
    if (Id == "hc.viewer.quick" || Id == "hc.book.follow") {
        auto* Source = Shelf->owner_.data();
        if (Set && Source && !Shelf->shelf_->Capture().follow_) {
            Set->SetActive(Source);
            Source->SetFocusView(Source->CurrentTabIndex());
        }
        Shelf->shelf_->SetFollow(!Shelf->shelf_->Capture().follow_);
    } else if (Id == "hc.panel.toggleSolo" || Id == "hc.viewer.fullscreen") {
        auto* Main = qobject_cast<QMainUI*>(Panel->window());
        if (!Main || !Main->Solo()) return false;
        auto* Mode = Main->Solo();
        if (Id == "hc.viewer.fullscreen") Mode->Fullscreen().Toggle();
        else if (Mode->Active() && !Mode->IsHidden(Into)) Mode->ShowBoth();
        else {
            Mode->ShowOnly(Into);
            Into->Document()->EnsureKeyboardFocusOnView();
        }
    } else if (Id == "hc.book.next" || Id == "hc.book.previous" || Id == "hc.book.bookmark") {
        auto* Doc = Into->Document();
        if (Id == "hc.book.bookmark") Doc->Document()->Send({{"action","hostKey"},{"id",
            Doc->book_->Part().kind_ == hc::books::Kind::Epub ? "epub.bookmark-add" : "image.bookmarkSave"}});
        else Doc->Document()->Send({{"action","hostKey"},{"id",Id == "hc.book.next" ? "image.volumeNext" : "image.volumePrevious"}});
    } else if (Id == "hc.book.resume" || Id == "hc.navigate.open") {
        auto* Target = Shelf ? Shelf : View;
        if (!Target) return false;
        Target->action(Action::Resume,{});
    } else if (Id == "hc.book.info") {
        if (Binding) ShowInfo(Panel,{Binding->Item().id_,Binding->Part().id_},true);
        else if (View) View->action(Action::Select,{});
        else return false;
    } else {
        Action What;
        if (Id == "hc.book.edit" || Id == "hc.file.edit") What = Action::Edit;
        else if (Id == "hc.book.separate" || Id == "hc.viewer.open") What = Action::Separate;
        else if (Id == "hc.book.remove" || Id == "hc.file.delete") What = Action::DeleteFile;
        else if (Id == "hc.book.folder") What = Action::OpenFolder;
        else return false;
        if (Binding) Request(Panel,What,Binding->Item(),Binding->Part());
        else if (View) View->action(What,{});
        else return false;
    }
    return true;
}

void BookPanel::UpdateKeys(CmpPanel* Panel, QWidget* Bar)
{
    if (!Bar) return;
    for (auto* Button : Bar->findChildren<QPushButton*>()) {
        const auto Name = Button->objectName();
        if (Name.startsWith("hc.document.hc.")) Button->setEnabled(enabled(Panel,Name.mid(12)));
    }
}

bool BookPanel::Redirected(const QString& Id)
{
    return Id == "hc.file.edit" || Id == "hc.file.delete" || Id == "hc.viewer.open" || Id == "hc.navigate.open" ||
        Id == "hc.viewer.quick" || Id == "hc.viewer.fullscreen" || Id == "hc.panel.toggleSolo";
}

void BookPanel::RestoreCommands(CommandUiBridge* Bridge, CmpPanel* Panel)
{
    auto* Window = Bridge->Current();
    if (!Window) return;
    auto Saved = Window->property("hc.book.commands").toMap();
    if (Saved.isEmpty()) return;
    const bool Books = Active(Panel);
    for (auto It = Saved.begin(); It != Saved.end();) {
        if (Books && (Redirected(It.key()) || Blocked(Panel,It.key()))) { ++It; continue; }
        if (auto* A = Window->Action(It.key())) A->setEnabled(It.value().toBool());
        It = Saved.erase(It);
    }
    Window->setProperty("hc.book.commands",Saved);
}

void BookPanel::UpdateCommands(CmpPanel* Panel, CommandUiBridge* Bridge)
{
    auto* Window = Bridge->Current();
    if (!Window) return;
    const bool Books = Active(Panel);
    if (Books) UpdateKeys(Panel,Panel->window()->findChild<QWidget*>("hc.functionBar"));
    if (!Books && Window->property("hc.booksActive").isValid() && !Window->property("hc.booksActive").toBool()) return;
    Window->setProperty("hc.booksActive",Books);
    auto Saved = Window->property("hc.book.commands").toMap();
    for (const auto& Command : GlobalBuiltInCMDs) {
        const auto Id = hc::ui::CommandId(Command.Name);
        auto* A = Window->Action(Id);
        if (!A) continue;
        if (Id.startsWith("hc.book.")) A->setEnabled(enabled(Panel,Id));
        else if (Books && (Redirected(Id) || Blocked(Panel,Id))) {
            if (!Saved.contains(Id)) Saved.insert(Id,A->isEnabled());
            A->setEnabled(Redirected(Id) && enabled(Panel,Id));
        }
    }
    if (!Saved.isEmpty()) Window->setProperty("hc.book.commands",Saved);
}
