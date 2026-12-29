#include "stdafx.h"

/// UIs
#include "HyperCommander/UIs/bookBinding.hpp"
#include "HyperCommander/UIs/cmpPanelBooks.hpp"
#include "HyperCommander/UIs/cmpPanel.hpp"
#include "HyperCommander/UIs/Components/documentPage.hpp"
#include "HyperCommander/UIs/dlgMain.hpp"
#include "HyperCommander/UIs/panelSet.hpp"
#include "HyperCommander/UIs/panelTree.hpp"
#include "HyperCommander/UIs/workspaceManager.hpp"
#include "HyperCommander/UIs/workspacePage.hpp"
#include "HyperCommander/UIs/dlgRecycle.hpp"
#include "HyperCommander/UIs/soloMode.hpp"
#include "HyperCommander/UIs/previewFullscreen.hpp"
#include "UniqueLibs/builtInFsModel.hpp"
#include "UniqueLibs/fileJobUi.hpp"
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/commandUiBridge.hpp"

/// 기타 헤더파일
#include "bookOptionsTest.hpp"
#include "ui/bookFixture.hpp"

/// 고유 라이브러리
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/document/documentViewPane.hpp"
#include "UniqueLibs/document/imageBook.hpp"
#include "UniqueLibs/document/imageReadingView.hpp"
#include "UniqueLibs/document/imageResampler.hpp"
#include "UniqueLibs/qtPluginViewerSurface.hpp"
#include "UniqueLibs/recycle/recycleUi.hpp"

/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QPdfWriter>
#include <QPainter>
#include <QScrollArea>
#include <QScrollBar>
#include <QtTest>

namespace hc::document
{
    // 오프스크린에서는 별도 프로세스의 HWND를 넣지 못한다. 같은 뷰어의 실제 QWidget을 연결한다.
    struct BookTestSurface
    {
        static DocumentTabs* Documents(QMainUI* Main)
        {
            auto& App = Main->Windows();
            if (auto* Tabs = App.DocumentsIfCreated()) return Tabs;
            auto* Controller = new QtPluginViewerController(Main,{});
            hc::plugins::PluginViewerOptions Options;
            Options.approval_.reviewed_.id_ = "builtin.hyperviewer";
            auto* Tabs = new DocumentTabs(Controller,std::move(Options),&App);
            Controller->setParent(Tabs);
            return Tabs;
        }
        static void Prepare(DocumentTab* Tab)
        {
            Tab->hide();
            Tab->state_ = DocumentTab::State::Open;
        }
        static bool WantsFocus(DocumentTab* Tab) { return Tab->focus_; }
        static void Ready(DocumentTab* Tab)
        {
            emit Tab->surface_->Ready("test");
            QCoreApplication::sendPostedEvents(Tab,QEvent::MetaCall);
        }
        static void PreviewRunning(DocumentTab* Tab)
        {
            Prepare(Tab);
            Tab->running_ = true;
        }
        static void DelayedAck(DocumentTab* Tab)
        {
            Tab->running_ = true;
            Tab->lastCommand_ = 42;
            QTimer::singleShot(120,Tab,[Tab] { Tab->lastCommand_ = 0; Tab->running_ = false; });
        }
        static void FinishLate(DocumentTab* Tab, bool Park)
        {
            Tab->closing_ = true;
            Tab->operation_ = 42;
            Tab->retiring_ = !Park;
            auto State = Tab->bookConfig_;
            State["seq"] = 9;
            State["ready"] = true;
            State["position"] = QJsonObject{{"page",12},{"pageCount",20},{"progress",0.6}};
            State["event"] = QJsonObject{{"action","book.rate"},{"seq",1},{"rating",2}};
            // 닫기 명령 뒤에 도착한 마지막 문서 상태. 다음 응답에서는 문서가 이미 사라진다.
            QTimer::singleShot(10,Tab,[Tab,State,Park] {
                plugins::PluginViewerDetails Info;
                Info.idle_ = false;
                Info.documentChannel_ = true;
                Info.documentState_["documents"] = QJsonArray{QJsonObject{{"view",QJsonObject{{"book",State}}}}};
                Tab->settle(Info);
                Tab->release(Park ? DocumentTab::State::Parked : DocumentTab::State::Closed);
            });
        }
        static QString Binding(DocumentTab* Tab) { return Tab->bookConfig_["binding"].toString(); }
        static QJsonObject Attach(DocumentTab* Tab, DocumentViewPane* Pane, qint64 Bytes)
        {
            Tab->hide();
            Tab->state_ = DocumentTab::State::Open;
            Tab->name_ = QString::fromStdString(Tab->Location().root_);
            Tab->parentWidget()->layout()->addWidget(Pane);
            QObject::connect(Pane,&DocumentViewPane::ViewStateChanged,Tab,[Tab,Pane=QPointer<DocumentViewPane>(Pane),Bytes] {
                if (!Pane) return;
                auto View = Pane->ViewState();
                View["bookBytes"] = Bytes;
                Tab->record_["view"] = View;
                const auto State = View["book"].toObject();
                if (State.isEmpty() || Tab->bookState_ == State) return;
                Tab->bookState_ = State;
                emit Tab->bookChanged(State);
                emit Tab->changed();
            },Qt::QueuedConnection);
            QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
            return Tab->bookConfig_;
        }
    };
}

namespace
{
    using namespace hc::books;
    namespace B = hc::books::ui;
    class FakeStore final : public Library
    {
    public:
        using Library::Library;
        RequestId Submit(Request Value) override
        {
            const auto Id = ++serial_;
            if (const auto* C = std::get_if<Change>(&Value)) writes_.append(*C);
            if (const auto* F = std::get_if<FindVolume>(&Value)) finds_.append(*F);
            if (std::holds_alternative<Scan>(Value)) { scans_.append(Id); return Id; }
            QTimer::singleShot(std::holds_alternative<Change>(Value) ? delay_ : 0,this,[this,Id,Value] {
                if (const auto* Find = std::get_if<FindVolume>(&Value)) {
                    for (const auto& W : std::as_const(listing_.works_)) for (const auto& V : W.volumes_) {
                        if (Find->volumeId_.isEmpty() ? QDir::fromNativeSeparators(V.path_) != QDir::fromNativeSeparators(Find->path_) : V.id_ != Find->volumeId_) continue;
                        emit found(Id,W);
                        emit finished(Id,{});
                        return;
                    }
                    emit finished(Id,"volume-not-found");
                    return;
                }
                if (cancelled_.remove(Id)) { emit finished(Id,"cancelled"); return; }
                if (std::holds_alternative<SuggestFolders>(Value))
                    emit suggested(Id,{{hc::books::Folder{"D:\\만화"},32,0,0,4,6893422510LL},
                                       {hc::books::Folder{"D:\\책"},0,6,5,0,247463936},
                                       {hc::books::Folder{"C:\\Users\\haneul\\Documents"},0,0,214,0,1932735283}});
                if (auto* Q = std::get_if<Query>(&Value)) {
                    auto L = listing_;
                    B::applyFixture(*Q,L);
                    emit listed(Id,L);
                }
                if (auto* C = std::get_if<Cover>(&Value)) {
                    QImage Image;
                    if (!images_.isEmpty()) Image.load(images_ + "/" + C->key_ + ".png");
                    if (Image.isNull()) { Image = QImage(140,210,QImage::Format_RGB32); Image.fill(Qt::lightGray); }
                    emit coverReady(Id,C->key_,Image);
                }
                if (auto* C = std::get_if<Change>(&Value)) {
                    if (!failure_.isEmpty()) { emit finished(Id,failure_); return; }
                    committed_.append(*C);
                    if (auto* R = std::get_if<Rate>(C))
                        for (auto& W : listing_.works_) if (W.id_ == R->workId_) W.rating_ = R->rating_;
                    emit changed(++listing_.revision_,{});
                }
                emit finished(Id,{});
            });
            return Id;
        }
        void Cancel(RequestId Id) override {
            cancelled_.insert(Id);
            if (scans_.contains(Id)) QTimer::singleShot(0,this,[this,Id] { emit finished(Id,"cancelled"); });
        }
        QList<RequestId> scans_;
        QList<FindVolume> finds_;
        QString failure_;
        RequestId serial_ = 0;
        QSet<RequestId> cancelled_;
        int delay_ = 0;
        QList<Change> writes_, committed_;
        Listing listing_;
        QString images_ = qEnvironmentVariable("HC_BOOK_ART");
    };

    class BinHost final : public hc::recycle::Host
    {
    public:
        QWidget* Window() const override { return panel_->window(); }
        CmpPanel* ActivePanel() const override { return panel_; }
        CmpPanel* OtherPanel() const override { return nullptr; }
        CFSModel* Model(CmpPanel*) const override { return nullptr; }
        std::vector<hc::storage::EntrySnapshot> Selection(const QModelIndex&) const override { return {}; }
        bool HasSelection() const override { return false; }
        std::uint64_t SelectionCount(const QModelIndex&) const override { return 0; }
        hc::ui::RecycleEntry Describe(const hc::storage::EntrySnapshot&) const override { return {}; }
        using Done = std::function<void(const hc::operations::JobResult&)>;
        hc::storage::Result<std::string> Submit(hc::operations::FileOperationRequest, std::vector<hc::storage::Locator>, Done) override
        { return std::string(); }
        void Send(const QModelIndex&,bool,Done) override { QFAIL("unexpected selection"); }
        void SendPaths(const QStringList& Paths,bool,Done Complete) override
        {
            QCOMPARE(Paths.size(),1);
            ++calls_;
            hc::operations::JobResult Result;
            Result.snapshot_.state_ = outcome_;
            Result.snapshot_.completedItems_ = outcome_ == hc::operations::JobState::Completed ? 1 : 0;
            Complete(Result);
        }
        void PromptDelete(const QModelIndex&) override { QFAIL("unexpected delete"); }
        void Message(const QString&) override {}
        CmpPanel* panel_ = nullptr;
        int calls_ = 0;
        hc::operations::JobState outcome_ = hc::operations::JobState::Failed;
    };

    class BookIntegration final : public QObject
    {
        Q_OBJECT
        QMainUI* main_ = nullptr;
        CmpPanel *left_ = nullptr, *right_ = nullptr;
        CPanelSet* panels_ = nullptr;
        QString root_, shots_;
        FakeStore* store_ = nullptr;
        QMetaObject::Connection previewStub_;

        bool shot(const QString& Board)
        {
            // 단추 줄의 켜짐 상태는 250 ms마다 갱신된다.
            QTest::qWait(shots_.isEmpty() ? 230 : 330);
            if (shots_.isEmpty()) return true;
            const auto Image = main_->grab();
            const auto Scale = Image.devicePixelRatio();
            return Image.size() == QSize(1920,1000)*Scale &&
                Image.save(shots_ + "/" + Board + (Scale > 1.4 ? "-150.png" : ".png"));
        }

    private slots:
        void initTestCase()
        {
            QVERIFY(QStandardPaths::isTestModeEnabled());
            QCOMPARE(QGuiApplication::platformName(),QString("offscreen"));
            root_ = hc::settings::Paths().directory_;
            QVERIFY(QDir::cleanPath(root_).startsWith(QDir::cleanPath(QDir::tempPath()),Qt::CaseInsensitive));
            for (auto* W : QApplication::topLevelWidgets()) if (auto* M = qobject_cast<QMainUI*>(W)) main_ = M;
            QVERIFY(main_);
            main_->showNormal();
            main_->resize(1920,1000);
            QTRY_VERIFY((panels_ = CPanelSet::Of(main_)) && panels_->Count() == 2);
            QTRY_VERIFY(main_->findChild<CWorkspaceUi*>());
            QTest::qWait(200);
            left_ = panels_->At(0);
            right_ = panels_->At(1);
            shots_ = qEnvironmentVariable("HC_BOOK_FULL");
            if (!shots_.isEmpty()) QVERIFY(QDir().mkpath(shots_));
        }

        void lazy()
        {
            QVERIFY(!BookService::Existing());
            QVERIFY(!QFileInfo::exists(root_ + "/meta/library.db"));
            QVERIFY(!QFileInfo::exists(root_ + "/covers"));
        }

        void ordinary()
        {
            using namespace hc::document;
            QVERIFY(!BookService::Existing());
            QTemporaryDir Dir(root_ + "/ordinary-XXXXXX");
            QImage Image(32,48,QImage::Format_RGB32);
            Image.fill(Qt::white);
            for (int I=0; I<4; ++I) QVERIFY(Image.save(Dir.filePath(QString::number(I)+".png")));
            auto Images = OpenImageBook(Dir.path());
            QVERIFY(Images.HasValue());
            {
                ImageReadingView View;
                View.Load(Images.Value(),Image);
                View.GoTo(2);
                View.SetFit(2);
                View.ToggleBookmark();
                View.SavePosition();
            }
            const auto Previous = qApp->property("privateReading");
            const auto Reset = qScopeGuard([Previous] { qApp->setProperty("privateReading",Previous); });
            qApp->setProperty("privateReading",true);
            {
                ImageReadingView View;
                View.Load(Images.Value(),Image);
                QVERIFY(View.property("readingHistoryRestored").toBool());
                QCOMPARE(View.CurrentPage(),2);
                QCOMPARE(View.State()["fit"].toInt(),2);
                QCOMPARE(View.State()["bookmark"].toObject()["page"].toInt(),2);
            }
            QtPluginViewerController Controller(main_,{});
            hc::plugins::PluginViewerOptions Options;
            Options.approval_.reviewed_.id_ = "builtin.hyperviewer";
            DocumentTabs Tabs(&Controller,std::move(Options));
            auto* Page = CDocumentPage::Open(Tabs,{hc::storage::LocatorKind::Local,Dir.filePath("0.png").toStdString()},{},left_);
            QVERIFY(Page);
            BookTestSurface::Prepare(Page->Document());
            QVERIFY(left_->OpenToolTab(Page,"0.png") >= 0);
            connect(Page,&CDocumentPage::closeRequested,Page,[Panel=left_,Page] { Panel->CloseToolTab(Page); });
            panels_->SetActive(left_);
            QCOMPARE(left_->Document(),Page);
            auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
            QStandardItemModel List(1,1);
            for (const auto& Id : QStringList{"hc.file.hash","hc.clipboard.copyPath","hc.selection.all"}) {
                auto* Action = Bridge->Action(Id);
                QVERIFY2(Action,qPrintable(Id));
                const auto Enabled = Action->isEnabled();
                Action->setEnabled(true);
                QSignalSpy Called(Action,&QAction::triggered);
                QVERIFY(Bridge->ExecuteCommand(Id,List.index(0,0)));
                Action->setEnabled(Enabled);
                QCOMPARE(Called.size(),0);
            }
            left_->CloseToolTab(Page);
            QTRY_VERIFY(left_->ToolTab(Page) < 0);
            // 파일 화면에서도 패널 이동 키가 실행된다.
            auto* Set = CPanelSet::Of(main_);
            Set->SetActive(left_);
            for (const auto& [Key,Into] : {std::pair{Qt::Key_Right,right_},std::pair{Qt::Key_Left,left_}}) {
                QKeyEvent Press(QEvent::KeyPress,Key,Qt::ControlModifier|Qt::AltModifier|Qt::ShiftModifier);
                QVERIFY(TyStCommandMgr::GetInstance()->ProcessKeyPressEvent(&Press,{}));
                QCOMPARE(Set->Active(),Into);
            }
            QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
            QVERIFY(!BookService::Existing());
        }

        void options() { hc::tests::BookOptions(main_); }

        void workspaceOptions()
        {
            using Theme = fm::style::ThemeManager;
            auto& Style = Theme::instance();
            const auto Old = Style.scheme();
            const auto Restore = qScopeGuard([&] { Style.setScheme(Old); });
            QMainOpts Dialog(main_);
            Dialog.show();
            auto* Area = Dialog.findChild<QWidget*>("hc.settings.pageArea");
            auto* Windows = Dialog.findChild<QWidget*>("hc.settings.workspace.windows");
            QVERIFY(Area && Windows);
            for (bool Dark : {false, true}) {
                Style.setScheme(Dark ? Theme::Scheme::Dark : Theme::Scheme::Light);
                Dialog.resize(qMin(1315, Dialog.screen()->availableGeometry().width() - 24), 850);
                for (const auto* Key : {"workspaces", "books", "workspaces"}) {
                    const bool Books = QLatin1StringView(Key) == u"books";
                    Dialog.ShowSearchPage(Key);
                    QTest::qWait(160);
                    auto* Page = Dialog.findChild<QWidget*>(Books ? "hc.settings.books" : "hc.settings.workspaces");
                    QVERIFY(Page && Page->isVisible());
                    QCOMPARE(Windows->isVisible(), !Books);
                    QCOMPARE(Area->layout()->contentsMargins(), Books ? QMargins() : QMargins(23, 15, 23, 15));
                    auto* Scroll = Page->findChild<QScrollArea*>();
                    QVERIFY(Scroll && Scroll->isVisible());
                    const int Overflow = Scroll->horizontalScrollBar()->maximum();
                    qInfo() << "book options viewport, minimum, overflow" << Key << Dialog.size() << Scroll->viewport()->width()
                            << Scroll->widget()->minimumSizeHint().width() << Overflow;
                    if (!shots_.isEmpty()) {
                        const auto Name = QString("Options-%1-%2-%3.png").arg(QString::fromLatin1(Key), Dark ? "dark" : "light")
                            .arg(qRound(Dialog.devicePixelRatioF() * 100));
                        QVERIFY(Dialog.grab().save(QDir(shots_).filePath(Name)));
                    }
                    QCOMPARE(Overflow, 0);
                }
            }
        }

        void lateReader_data()
        {
            QTest::addColumn<bool>("Park");
            QTest::newRow("close-or-replace") << false;
            QTest::newRow("park") << true;
        }
        void lateReader()
        {
            QFETCH(bool,Park);
            using namespace hc::document;
            FakeStore Store;
            Store.delay_ = 65;
            BookService Service({root_,root_+"/covers",false},{},nullptr,&Store);
            const auto Item = B::fixture().works_.first();
            BookBinding Binding(Service,Item,*Selected(Item),false,nullptr);
            QtPluginViewerController Controller(main_,{});
            hc::plugins::PluginViewerOptions Options;
            Options.approval_.reviewed_.id_ = "builtin.hyperviewer";
            DocumentTabs Tabs(&Controller,std::move(Options));
            QWidget Host;
            auto* Tab = Tabs.Open({hc::storage::LocatorKind::Local,(root_+"/late.cbz").toStdString()},{},&Host);
            QVERIFY(Tab);
            Binding.send_ = [Tab](QJsonObject Config) { Tab->ConfigureBook(Config); };
            connect(Tab,&DocumentTab::bookChanged,&Binding,&BookBinding::Receive);
            connect(Tab,&DocumentTab::bookReleased,&Binding,[&](bool Closed) {
                if (Closed) Binding.Stop(); else Binding.Restart();
            });
            Binding.Configure();
            QVERIFY(!BookTestSurface::Binding(Tab).isEmpty());
            BookTestSurface::FinishLate(Tab,Park);
            QTRY_COMPARE(Tab->CurrentState(),Park ? DocumentTab::State::Parked : DocumentTab::State::Closed);
            QCOMPARE(Store.writes_.size(),2);
            Service.FinishWrites();
            QCOMPARE(Store.committed_.size(),2);
            int Stars = -1, LastPage = -1;
            for (const auto& C : Store.committed_) {
                if (const auto* R = std::get_if<Rate>(&C)) Stars = R->rating_;
                if (const auto* R = std::get_if<SetReading>(&C)) LastPage = R->reading_.position_.page_;
            }
            QCOMPARE(Stars,2);
            QCOMPARE(LastPage,12);
        }

        void lateMetadata()
        {
            FakeStore Store;
            Store.delay_ = 70;
            BookService Service({root_,root_+"/covers",false},{},nullptr,&Store);
            auto* Previous = BookService::Existing();
            BookService::UseForTests(&Service);
            const auto Reset = qScopeGuard([&] { BookService::UseForTests(Previous); });
            QVERIFY(left_->AddTabOrTell());
            BookPanel::Restore(left_,{{"kind","books.info"}});
            auto* Info = BookPanel::Current(left_)->findChild<B::BookInfoPage*>();
            QVERIFY(Info);
            emit Info->changeRequested(EditMetadata{"moon:3",{}});
            QCOMPARE(Store.writes_.size(),1);
            QElapsedTimer Time;
            Time.start();
            Service.FinishWrites();
            const auto Saved = Store.committed_.size();
            left_->CloseTab();
            QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
            QCOMPARE(Saved,1);
            QVERIFY(Time.elapsed() < 1000);
        }

        void rollback()
        {
            FakeStore Store;
            Store.listing_ = B::fixture();
            BookService Service({root_,root_+"/covers",false},{},nullptr,&Store);
            auto Item = Store.listing_.works_.first();
            auto Part = *Selected(Item);
            BookBinding Binding(Service,Item,Part,false,nullptr);
            QJsonObject Config;
            int Sent = 0;
            Binding.send_ = [&](QJsonObject Data) { Config = Data; ++Sent; };
            QString Failure;
            Binding.failed_ = [&](QString Error) { Failure = Error; };
            Binding.Configure();
            QTRY_VERIFY(!Service.Catalog().works_.isEmpty());
            const int Before = Sent;
            Store.failure_ = "disk-full";
            auto Rating = Config;
            Rating["seq"] = 1;
            Rating["event"] = QJsonObject{{"action","book.rate"},{"seq",1},{"rating",2}};
            Binding.Receive(Rating);
            QTRY_VERIFY(Failure.contains("disk-full"));
            QVERIFY(Sent > Before);
            QCOMPARE(Config["rating"].toInt(),Item.rating_);
            QCOMPARE(Store.committed_.size(),0);
            Part.metadata_.number_ = "3";
            QCOMPARE(BookCaption("달빛 3권",Part),QString("달빛 3"));
            QCOMPARE(BookCaption("Volume 3",Part),QString("Volume 3"));
            for (auto& W : Store.listing_.works_) for (auto& V : W.volumes_) if (V.id_ == Part.id_) V.path_ = root_+"/moved.cbz";
            emit Store.changed(++Store.listing_.revision_,{});
            QTRY_COMPARE(Binding.Part().path_,root_+"/moved.cbz");
        }

        void bookKeys()
        {
            auto* Keys = TyStCommandMgr::GetInstance();
            const auto Old = hc::settings::AppSettings().Read(hc::settings::Section::Shortcuts);
            const auto Reset = qScopeGuard([&] {
                hc::settings::AppSettings().Put(hc::settings::Section::Shortcuts,Old);
                Keys->Refresh();
            });
            Keys->Refresh();
            FakeStore Store;
            BookService Service({root_,root_+"/covers",false},{},nullptr,&Store);
            const auto Item = B::fixture().works_.first();
            BookBinding Binding(Service,Item,*Selected(Item),false,nullptr);
            QJsonObject Config;
            QStringList Commands;
            Binding.send_ = [&](QJsonObject Value) { Config = Value; };
            Binding.command_ = [&](QString Id) { Commands << Id; };
            Binding.Configure();
            const auto Map = [&] { return Config["hostShortcuts"].toObject(); };
            QCOMPARE(Map()["Ctrl+Alt+Shift+Left"].toString(),"hc.panel.focusLeft");
            QCOMPARE(Map()["F3"].toString(),"hc.viewer.open");
            QCOMPARE(Map()["F4"].toString(),"hc.file.edit");
            for (const auto Value : Map()) {
                QVERIFY(Value != "hc.file.delete");
                QVERIFY(Value != "hc.workspace.delete");
                QVERIFY(Value != "hc.workspace.new");
            }
            const auto Post = [&](int Seq,QString Id) {
                auto State = Config;
                State["seq"] = Seq;
                State["event"] = QJsonObject{{"seq",Seq},{"action","book.command"},{"commandId",Id}};
                Binding.Receive(State);
            };
            Post(1,"hc.file.delete");
            Post(2,"hc.workspace.delete");
            Post(3,"unknown");
            Post(4,"hc.file.edit");
            Post(4,"hc.file.edit");
            QCOMPARE(Commands,QStringList{"hc.file.edit"});
            Keys->DelShortcut(QKeyCombination(Qt::Key_F4),"hc.file.edit");
            QVERIFY(!Map().contains("F4"));
            Post(5,"hc.file.edit");
            QCOMPARE(Commands.size(),1);
            Keys->SetShortcutWithCMD(Qt::CTRL | Qt::Key_F12,"hc.file.edit");
            QCOMPARE(Map()["Ctrl+F12"].toString(),"hc.file.edit");
            Post(6,"hc.file.edit");
            QCOMPARE(Commands.size(),2);
        }

        void binding()
        {
            FakeStore Store;
            BookService Service({root_,root_+"/covers",false},{},nullptr,&Store);
            const auto Item = B::fixture().works_.first();
            BookBinding Binding(Service,Item,*Selected(Item),false,nullptr);
            QJsonObject Config;
            Binding.send_ = [&](QJsonObject Value) { Config = Value; };
            int Actions = 0, Acks = 0;
            Binding.action_ = [&](QString, int) { ++Actions; };
            Binding.acknowledge_ = [&](QString,int) { ++Acks; };
            Binding.Configure();
            QVERIFY(!Config["binding"].toString().isEmpty());
            QVERIFY(Config["next"].isObject() && Config["previous"].isObject());
            auto Post = [&](int Seq, bool Private = false, bool Old = false) {
                Binding.Receive({{"version",1},{"binding",Old ? QJsonValue("late") : Config.value("binding")},
                    {"volumeId",Config.value("volumeId")},{"seq",Seq},{"ready",true},{"privateReading",Private},
                    {"position",QJsonObject{{"page",Seq},{"pageCount",186},{"progress",Seq/186.}}}});
            };
            Post(1,false,true);
            QCOMPARE(Store.writes_.size(),0);
            Post(1); Post(2); Post(3); Post(2);
            QCOMPARE(Store.writes_.size(),1);
            QTest::qWait(300);
            QCOMPARE(Store.writes_.size(),1);
            QTRY_COMPARE_WITH_TIMEOUT(Store.writes_.size(),2,3000);
            QCOMPARE(std::get<SetReading>(Store.writes_.last()).reading_.position_.page_,3);
            Post(4);
            Binding.Flush();
            QCOMPARE(Store.writes_.size(),3);
            QJsonObject Event{{"version",1},{"binding",Config.value("binding")},{"volumeId",Config.value("volumeId")},
                {"seq",5},{"ready",false},{"event",QJsonObject{{"action","book.step"},{"direction",1},{"seq",1}}}};
            Binding.Receive(Event); Binding.Receive(Event);
            QCOMPARE(Actions,1);
            QCOMPARE(Acks,2);
            Store.writes_.clear();
            Post(6,true);
            Event["seq"] = 7;
            Event["event"] = QJsonObject{{"action","book.rate"},{"rating",3},{"seq",2}};
            Binding.Receive(Event);
            Binding.Stop();
            Post(8);
            QVERIFY(!Binding.View().contains("hc.book.page"));
            QVERIFY(Store.writes_.isEmpty());
        }

        void recycle()
        {
            auto* Host = new BinHost;
            Host->panel_ = left_;
            hc::recycle::RecycleUi Bin(std::unique_ptr<hc::recycle::Host>(Host),nullptr);
            QTemporaryFile Part(root_+"/sample-XXXXXX.cbz");
            QVERIFY(Part.open());
            int Changes = 0;
            auto Run = [&](bool Accept) {
                QTimer::singleShot(0,&Bin,[Accept] {
                    auto* Dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                    QVERIFY(Dialog);
                    if (Accept) Dialog->accept(); else Dialog->reject();
                });
                Bin.Drop(left_,{Part.fileName()},[&Changes] { ++Changes; });
            };
            Run(false);
            QCOMPARE(Host->calls_,0);
            QCOMPARE(Changes,0);
            Run(true);
            QCOMPARE(Host->calls_,1);
            QCOMPARE(Changes,0);
            Host->outcome_ = hc::operations::JobState::Completed;
            Run(true);
            QCOMPARE(Host->calls_,2);
            QCOMPARE(Changes,1);
            // UNC 경로는 원격 파일을 열거나 확인 창을 띄우지 않는다.
            Bin.Drop(left_,{"//invalid.invalid/unused/nothing.cbz"});
            QCOMPARE(Host->calls_,2);
        }

        void panels()
        {
            fm::style::ThemeManager::instance().setScheme(fm::style::ThemeManager::Scheme::Light);
            auto* Bar = main_->findChild<QWidget*>("hc.commandLine");
            QVERIFY(Bar);
            const auto General = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject();
            const bool Shown = General["showCommandLine"].toBool(true);
            store_ = new FakeStore(qApp);
            auto* Service = new BookService({root_,root_+"/covers",true},{},qApp,store_);
            QPointer<BookService> PreviousService = BookService::Existing();
            BookService::UseForTests(Service);
            auto* Controller = main_->findChild<CWorkspaceUi*>();
            QVERIFY(Controller);
            hc::ui::workspace::CreateRequest Request;
            Request.kind_ = hc::ui::workspace::Template::Books;
            Request.name_ = "서적";
            Request.icon_ = "book";
            Request.withFiles_ = Request.resumeLast_ = false;
            auto Space = Controller->Fill(Request);
            for (auto& Panel : Space.panels_) for (auto& Tab : Panel.tabs_)
                Tab.location_ = {hc::storage::LocatorKind::Local,QDir::toNativeSeparators(root_).toStdString()};
            auto* Added = main_->Workspaces()->Add(Space);
            QVERIFY(Added);
            QVERIFY(main_->Workspaces()->Switch(Added->Id()));
            panels_ = CPanelSet::Of(main_);
            QVERIFY(panels_ && panels_->Count() == 2);
            left_ = panels_->At(0);
            right_ = panels_->At(1);
            panels_->SetActive(left_);
            QVERIFY(BookPanel::Current(left_));
            QVERIFY(BookPanel::Current(right_));
            QTRY_VERIFY(Bar->isHidden());
            QVERIFY(shot("Start"));
            auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
            QVERIFY(Bridge);
            auto* Status = main_->findChild<QLabel*>("hc.books.folderStatus");
            QVERIFY(Status);
            QCOMPARE(Status->text(),QString("책 폴더 0곳"));
            auto* Keys = main_->findChild<QWidget*>("hc.functionBar");
            QVERIFY(Keys);
            const auto Buttons = Keys->findChildren<QPushButton*>();
            QCOMPARE(Buttons.size(),9);
            for (auto* Button : Buttons) QVERIFY(!Button->isEnabled());
            QVERIFY(!Bridge->Action("hc.book.resume")->isEnabled());
            commandState(Bridge);
            auto Failed = Bridge->Dispatch("hc.file.copy",{},"ui").get();
            QVERIFY(!Failed.HasValue());
            QCOMPARE(Failed.Failure().code_,std::string("book-command-unavailable"));
            QVERIFY(Bridge->ExecuteCommand("hc.commandLine.activate"));
            QTRY_VERIFY(Bar->isVisible());
            targetFiles();
            QTRY_VERIFY(Bar->isHidden());
            QCOMPARE(hc::settings::AppSettings().Read(hc::settings::Section::General).toObject()["showCommandLine"],General["showCommandLine"]);
            QString Error;
            auto Settings = B::fixtureSettings();
            for (auto& F : Settings.folders_) F.automatic_ = false;
            QVERIFY2(Service->Save(Settings,Error),qPrintable(Error));
            QTRY_COMPARE(Status->text(),QString("책 폴더 3곳"));
            QVERIFY2(Service->Save(B::fixtureSettings(),Error),qPrintable(Error));
            ScanStatus Scan;
            Scan.folder_ = Settings.folders_.first().path_;
            Scan.indexed_ = true;
            emit store_->scanChanged(42,Scan);
            QTRY_COMPARE(Status->text(),QString("책 폴더 3곳 지켜보는 중 · 색인 정상"));
            store_->listing_ = B::fixture();
            for (auto& Item : store_->listing_.works_) for (auto& V : Item.volumes_) {
                V.path_ = root_ + "/" + QString(V.id_).replace(':','-') + "." + QFileInfo(V.path_).suffix();
            }
            auto State = QJsonObject{{"kind","books.shelf"},{"version",1},{"selection",QJsonObject{{"workId","moon"},{"volumeId","moon:3"}}},
                {"query",QJsonObject{{"category","all"},{"text","달빛"},{"filters",QJsonObject{{"genre",QJsonArray{"SF"}}}},{"sort","author"}}},
                {"view","list"},{"grouped",false},{"treeVisible",false},{"follow",false},{"scroll",14},{"layout","both"}};
            BookPanel::Restore(left_,State);
            QCOMPARE(BookPanel::Current(left_)->Capture(),State);
            auto RoundTrip = left_->CaptureWorkspace();
            QCOMPARE(RoundTrip.tabs_.first().view_["system"].toObject(),State);
            left_->RestoreWorkspace(RoundTrip,{});
            QVERIFY(BookPanel::Current(left_));
            QCOMPARE(BookPanel::Current(left_)->Capture(),State);
            BookPanel::Restore(right_,{{"kind","books.shelf"}});
            right_->SetSearch("여름");
            QTest::qWait(150);
            QCOMPARE(left_->Search(),QString("달빛"));
            QCOMPARE(right_->Search(),QString("여름"));
            store_->Submit(Change{Rate{"moon",3}});
            QTRY_VERIFY(!Service->Catalog().works_.isEmpty() && Service->Catalog().works_.first().rating_ == 3);
            QCOMPARE(left_->Search(),QString("달빛"));
            QCOMPARE(right_->Search(),QString("여름"));
            BookPanel::Restore(right_,{{"kind","books.info"}});
            store_->Submit(Change{Rate{"moon",5}});
            BookPanel::Restore(left_,{{"kind","books.shelf"},{"selection",State["selection"]}});
            QTRY_VERIFY(!BookPanel::Current(left_)->left_.isEmpty());
            QTRY_COMPARE(Service->Catalog().works_.first().rating_,5);
            koreanSearch();
            auto* Shelf = BookPanel::Current(left_)->findChild<B::ShelfPage*>();
            QVERIFY(Shelf);
            Shelf->SetSettings(B::fixtureSettings());
            Shelf->SetLayout(Layout::ReadWide);
            Shelf->SetLayout(Layout::Both);
            const auto Detail = [&](const QString& Id) {
                // 시안의 경로는 표시 전용으로 넘긴다. 여는 동작은 임시 폴더의 경로만 받는다.
                auto* View = BookPanel::Current(right_);
                auto* Info = View ? View->findChild<B::BookInfoPage*>() : nullptr;
                if (!Info) return;
                const auto Example = B::fixture();
                const auto Work = B::findWork(Example,Id);
                Info->SetWork(Work,Work.currentVolumeId_,Example.shelves_);
            };
            QTest::qWait(100);
            Detail("moon");
            QVERIFY(shot("Info"));
            QVERIFY(!Bridge->Action("hc.viewer.fullscreen")->isEnabled());
            QVERIFY(!Bridge->Action("hc.panel.toggleSolo")->isEnabled());
            QVERIFY(!Bridge->ExecuteCommand("hc.viewer.fullscreen"));
            QVERIFY2(main_->windowTitle().startsWith("모든 책"),qPrintable(main_->windowTitle()));
            // 책장과 책 정보에서도 본체의 패널 이동 키가 듣는다.
            auto* Set = CPanelSet::Of(main_);
            const auto Hop = [&](CmpPanel* From, Qt::Key Key) {
                Set->SetActive(From);
                BookPanel::Current(From)->EnsureKeyboardFocusOnView();
                auto* Focus = QApplication::focusWidget();
                if (!Focus || !From->isAncestorOf(Focus)) return false;
                QTest::keyClick(Focus,Key,Qt::ControlModifier|Qt::AltModifier|Qt::ShiftModifier);
                return true;
            };
            QVERIFY(Hop(left_,Qt::Key_Right));
            QCOMPARE(Set->Active(),right_);
            QVERIFY(Hop(right_,Qt::Key_Left));
            QCOMPARE(Set->Active(),left_);
            auto& Theme = fm::style::ThemeManager::instance();
            Theme.setScheme(fm::style::ThemeManager::Scheme::Dark);
            QVERIFY(shot("InfoDark"));
            Theme.setScheme(fm::style::ThemeManager::Scheme::Light);
            BookPanel::Current(right_)->findChild<B::BookInfoPage*>()->SetWork({},{},{});
            QVERIFY(shot("StartInfo"));
            Detail("roof");
            QVERIFY(shot("GapInfo"));
            auto Online = store_->listing_;
            auto& Nas = store_->listing_;
            // 끊긴 폴더의 표시용 경로도 대역에서 가져오고 실제 동작 전에 임시 경로로 되돌린다.
            const auto Roof = B::findWork(B::fixture(),"roof");
            for (auto& W : Nas.works_) for (auto& V : W.volumes_) {
                if (!V.folder_.startsWith("\\")) continue;
                V.availability_ = Availability::Offline;
                if (const auto* Example = Selected(Roof,V.id_)) V.path_ = Example->path_;
            }
            auto Offline = Shelf->Capture();
            Offline.selection_ = {"roof","roof:1"};
            Shelf->Restore(Offline);
            BookPanel::ShowInfo(right_,Offline.selection_,true);
            emit store_->changed(++Nas.revision_,{});
            const auto Resume = [&] {
                return BookPanel::Current(right_)->findChild<QAbstractButton*>("bookResume");
            };
            QTRY_VERIFY(Resume() && !Resume()->isEnabled() && Resume()->text() == "연결 안 됨");
            Scan.works_ = 4;
            Scan.folder_ = Settings.folders_.last().path_;
            Scan.indexed_ = false;
            Scan.offline_ = true;
            emit store_->scanChanged(43,Scan);
            QCOMPARE(Service->FolderStatus(),QString("책 폴더 3곳 가운데 1곳 연결 안 됨"));
            QTRY_COMPARE(Status->text(),Service->FolderStatus());
            QVERIFY(shot("Nas"));
            Online.revision_ = Nas.revision_ + 1;
            store_->listing_ = Online;
            emit store_->changed(Online.revision_,{});
            QTRY_VERIFY(Resume() && Resume()->isEnabled());
            Offline.selection_ = {"moon","moon:3"};
            Shelf->Restore(Offline);
            Detail("moon");
            Scan.offline_ = false;
            Scan.running_ = true;
            Scan.folder_ = Settings.folders_[1].path_;
            Scan.found_ = 52;
            Scan.processed_ = 31;
            emit store_->scanChanged(44,Scan);
            QCOMPARE(Status->text(),QString("책 폴더 3곳 · 새 책 읽는 중"));
            Scan.running_ = false;
            Scan.indexed_ = true;
            emit store_->scanChanged(44,Scan);
            QCOMPARE(Status->text(),QString("책 폴더 3곳 가운데 1곳 연결 안 됨"));
            Scan.offline_ = true;
            emit store_->scanChanged(44,Scan);
            QCOMPARE(Status->text(),QString("책 폴더 3곳 가운데 2곳 연결 안 됨"));
            Scan.offline_ = false;
            emit store_->scanChanged(44,Scan);
            Scan.folder_ = Settings.folders_.last().path_;
            emit store_->scanChanged(43,Scan);
            QCOMPARE(Status->text(),QString("책 폴더 3곳 지켜보는 중 · 색인 정상"));
            readers(true);
            auto Follow = Shelf->Capture();
            Follow.view_ = View::List;
            Follow.selection_ = {"cat","cat:1"};
            Shelf->Restore(Follow);
            panels_->SetActive(left_);
            const int Tabs = right_->TabCount();
            int Closed = 0;
            const auto Watch = connect(right_,&CmpPanel::sigTabClosed,this,[&] { ++Closed; });
            Shelf->SetFollow(true);
            Shelf->actionRequested(B::Action::Preview,{"moon","moon:3"});
            Shelf->actionRequested(B::Action::Preview,{"cat","cat:1"});
            QTest::qWait(60);
            QCOMPARE(right_->TabCount(),Tabs);
            QTRY_VERIFY(right_->Document());
            QCOMPARE(right_->Document()->book_->Part().id_,QString("cat:1"));
            const auto Id = right_->DescribeTab(right_->CurrentTabIndex()).id_;
            QCOMPARE(right_->CaptureWorkspace().tabs_.size(),Tabs);
            Shelf->actionRequested(B::Action::Preview,{"moon","moon:3"});
            QTRY_VERIFY(right_->Document() && right_->Document()->book_->Part().id_ == "moon:3");
            QCOMPARE(right_->DescribeTab(right_->CurrentTabIndex()).id_,Id);
            QCOMPARE(right_->TabCount(),Tabs+1);
            QCOMPARE(panels_->Active(),left_);
            for (const auto& Board : QStringList{"Locked","Gone","Damaged"}) {
                auto Issue = B::findWork(B::fixture(),Board == "Locked" ? "roof" : Board == "Gone" ? "rail" : "inn");
                auto V = Issue.volumes_.at(1);
                V.id_ = Board;
                V.availability_ = Board == "Locked" ? Availability::Locked : Board == "Gone" ? Availability::Missing : Availability::Damaged;
                V.readablePages_ = 142;
                BookPanel::Open(right_,Issue,V,true);
                QCOMPARE(right_->DescribeTab(right_->CurrentTabIndex()).id_,Id);
                QCOMPARE(right_->TabCount(),Tabs+1);
                QVERIFY(shot(Board));
            }
            Shelf->SetFollow(false);
            QTRY_COMPARE(right_->TabCount(),Tabs);
            QCOMPARE(Closed,0);
            disconnect(Watch);
            Follow.view_ = View::Cover;
            Follow.selection_ = {"moon","moon:3"};
            Shelf->Restore(Follow);
            Shelf->SetLayout(Layout::ShelfWide);
            QVERIFY(shot("ShelfWide"));
            Shelf->SetLayout(Layout::Both);
            auto S = Shelf->Capture();
            S.view_ = View::List;
            S.selection_ = {"roof","roof:1"};
            Shelf->Restore(S);
            BookPanel::ShowInfo(right_,S.selection_,true);
            Detail("roof");
            QVERIFY(shot("List"));
            S.view_ = View::Spine;
            S.selection_ = {"silver","silver:9"};
            Shelf->Restore(S);
            BookPanel::ShowInfo(right_,S.selection_,true);
            Detail("silver");
            QVERIFY(shot("Spine"));
            S.view_ = View::Cover;
            S.selection_ = {"moon","moon:3"};
            Shelf->Restore(S);
            BookPanel::ShowInfo(right_,S.selection_,true);
            readers();
            panels_->SetActive(left_);
            scans(Shelf,Status);
            disconnect(previewStub_);
            existingTabs();
            panels_->SetActive(left_);
            operations(Shelf);

            // 시험에서는 뷰어가 본체와 같은 프로세스다. Qt의 전역 객체보다 문서와 전용 그림 작업을 먼저 끝낸다.
            const auto Pool = hc::document::ImageWorkerPool();
            const auto SpaceId = Added->Id();
            QPointer<CWorkspacePage> Page = Added;
            QVERIFY(main_->Workspaces()->Remove(SpaceId));
            QCOMPARE(main_->Workspaces()->Discard(SpaceId),QString());
            QVERIFY(!Page);
            QTRY_COMPARE(Bar->isVisible(),Shown);
            QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
            QVERIFY(Pool->waitForDone(10000));
            const auto Workers = qApp->findChildren<QThreadPool*>("hc.watermark.workers",Qt::FindDirectChildrenOnly);
            for (auto* Worker : Workers) {
                QVERIFY(Worker->waitForDone(10000));
                QCOMPARE(Worker->activeThreadCount(),0);
            }
            qInfo() << "Drained watermark pools" << Workers.size();
            QVERIFY(QThreadPool::globalInstance()->waitForDone(10000));
            BookService::UseForTests(PreviousService);
            delete Service;
            delete std::exchange(store_,nullptr);
        }
    private:
        void koreanSearch()
        {
            auto* Find = main_->findChild<QLineEdit*>("hc.mainFind");
            QVERIFY(Find);
            panels_->SetActive(left_);
            Find->setFocus();
            Find->clear();
            QInputMethodEvent Composing("빛",{});
            Composing.setCommitString("달");
            QApplication::sendEvent(Find,&Composing);
            QCOMPARE(Find->text(),QString("달"));
            const auto Cursor = Find->inputMethodQuery(Qt::ImCursorRectangle).toRect();
            emit store_->changed(++store_->listing_.revision_,{});
            QTest::qWait(130);
            emit left_->sigNavigationStateChanged();
            QCOMPARE(Find->text(),QString("달"));
            QCOMPARE(Find->inputMethodQuery(Qt::ImCursorRectangle).toRect(),Cursor);
            QInputMethodEvent Commit;
            Commit.setCommitString("빛");
            QApplication::sendEvent(Find,&Commit);
            QTRY_COMPARE(left_->Search(),QString("달빛"));
            QCOMPARE(Find->text(),QString("달빛"));
            Find->setSelection(0,1);
            emit left_->sigNavigationStateChanged();
            QCOMPARE(Find->selectedText(),QString("달"));
            Find->clear();
            QTRY_VERIFY(left_->Search().isEmpty());
            left_->SetFocusView(left_->CurrentTabIndex());
            QTest::qWait(150);
        }

        void existingTabs()
        {
            using namespace hc::document;
            main_->activateWindow();
            QTRY_VERIFY(main_->isActiveWindow());
            auto Item = B::findWork(store_->listing_,"summer");
            auto V = *Selected(Item);
            BookPanel::Open(right_,Item,V,true);
            auto* Page = right_->Document();
            QVERIFY(Page && Page->book_ && Page->book_->Preview());
            QVERIFY(!BookTestSurface::WantsFocus(Page->Document()));
            BookTestSurface::PreviewRunning(Page->Document());
            Page->Document()->show();
            BookPanel::Open(left_,Item,V);
            QCOMPARE(panels_->Active(),right_);
            QCOMPARE(right_->Document(),Page);
            QVERIFY(!Page->book_->Preview());
            QVERIFY(!Page->Document()->Running());
            QVERIFY(BookTestSurface::WantsFocus(Page->Document()));
            QVERIFY(Page->Document()->isVisible());
            QVERIFY2(Page->Document()->HasInputFocus(),QApplication::focusWidget() ? qPrintable(QApplication::focusWidget()->objectName()) : "no focus widget");
            const auto Command = [&](int Seq, const QString& Id) {
                emit Page->Document()->bookChanged({{"version",1},{"volumeId",V.id_},{"seq",Seq},
                    {"binding",BookTestSurface::Binding(Page->Document())},
                    {"event",QJsonObject{{"seq",Seq},{"action","book.command"},{"commandId",Id}}}});
            };
            panels_->SetActive(left_);
            Command(1,"hc.panel.focusLeft");
            panels_->SetActive(right_);
            QCoreApplication::processEvents();
            QCOMPARE(panels_->Active(),right_);
            Command(2,"hc.panel.focusLeft");
            QTRY_COMPARE_WITH_TIMEOUT(panels_->Active(),left_,1000);
            panels_->SetActive(right_);
            QLineEdit Other(main_);
            Other.show();
            Other.setFocus();
            QVERIFY(Other.hasFocus());
            BookTestSurface::Ready(Page->Document());
            QVERIFY(!BookTestSurface::WantsFocus(Page->Document()));
            QVERIFY(Other.hasFocus());
            Other.hide();
            right_->CloseToolTab(Page);
            QTRY_VERIFY(right_->ToolTab(Page) < 0);
            QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
            Item = B::findWork(store_->listing_,"season");
            V = *Selected(Item);
            auto* Tabs = main_->Windows().DocumentsIfCreated();
            QVERIFY(Tabs);
            const auto New = [&](const QString& Path) {
                auto* P = CDocumentPage::Open(*Tabs,{hc::storage::LocatorKind::Local,QDir::toNativeSeparators(Path).toStdString()},{},right_);
                if (P) {
                    BookTestSurface::Prepare(P->Document());
                    right_->OpenToolTab(P,"ordinary");
                    connect(P,&CDocumentPage::closeRequested,P,[Panel=right_,P] { Panel->CloseToolTab(P); });
                }
                return P;
            };
            Page = New(V.path_);
            QVERIFY(Page && !Page->book_);
            QCOMPARE(right_->Document(),Page);
            Page->Document()->RestoreDirty(true);
            QVERIFY(Page->Document()->HasChanges());
            BookPanel::Open(left_,Item,V);
            QVERIFY(!Page->book_);
            QCOMPARE(panels_->Active(),right_);
            QCOMPARE(right_->Document(),Page);
            Page->Document()->RestoreDirty(false);
            QVERIFY(!Page->Document()->HasChanges());
            BookPanel::Open(left_,Item,V);
            QVERIFY(Page->book_ && !Page->book_->Preview());
            right_->CloseToolTab(Page);
            QTRY_VERIFY(right_->ToolTab(Page) < 0);
            QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
            for (bool NewId : {false,true}) {
                Page = New(NewId ? V.path_ : root_+"/ordinary.pdf");
                QVERIFY(Page);
                BookPanel::BindDocument(right_,Page,{{"hc.book.volumeId",NewId ? QString("former") : V.id_},{"hc.book.title","saved"}});
                QCOMPARE(Page->bookTitle_,QString("saved"));
                if (NewId) {
                    QTRY_VERIFY(Page->book_);
                    QCOMPARE(Page->book_->Part().id_,V.id_);
                } else {
                    QTRY_VERIFY(Page->bookTitle_.isEmpty());
                    QVERIFY(!BookPanel::Active(right_));
                }
                right_->CloseToolTab(Page);
                QTRY_VERIFY(right_->ToolTab(Page) < 0);
                QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
            }
        }

        void operations(B::ShelfPage* Shelf)
        {
            auto Item = B::findWork(store_->listing_,"net");
            auto Old = *Selected(Item);
            auto Current = Old;
            QFile File(root_+"/moved-"+QUuid::createUuid().toString(QUuid::Id128)+".pdf");
            QVERIFY(File.open(QIODevice::WriteOnly));
            QCOMPARE(File.write("abc"),3);
            File.close();
            Current.path_ = File.fileName();
            Current.bytes_ = 3;
            Current.modifiedMs_ = QFileInfo(Current.path_).lastModified().toMSecsSinceEpoch();
            for (auto& W : store_->listing_.works_) if (W.id_ == Item.id_) W.volumes_[0] = Current;
            BookPanel::Request(left_,B::Action::Edit,Item,Old);
            QTRY_VERIFY(main_->findChild<B::MetadataDialog*>());
            auto* Editor = main_->findChild<B::MetadataDialog*>();
            bool Moved = false;
            for (auto* Widget : Editor->findChildren<QWidget*>()) Moved |= Widget->toolTip() == Current.path_;
            QVERIFY(Moved);
            store_->failure_ = "metadata-failed";
            emit Editor->changeRequested(EditMetadata{Old.id_,{}});
            Editor->reject();
            auto* View = BookPanel::Current(left_);
            QTRY_VERIFY(View->notice_.contains("metadata-failed"));
            store_->failure_.clear();
            Current.availability_ = hc::books::Availability::Ready;
            Item.volumes_[0] = Current;
            BookPanel::Open(right_,Item,Current);
            QPointer<CDocumentPage> Reader = right_->Document();
            QVERIFY(Reader && Reader->book_);
            hc::document::BookTestSurface::Prepare(Reader->Document());
            panels_->SetActive(left_);
            QTimer Cancel;
            bool Cancelled = false;
            connect(&Cancel,&QTimer::timeout,this,[&] {
                if (auto* Dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
                    Cancel.stop();
                    Dialog->reject();
                    Cancelled = true;
                }
            });
            Cancel.start(10);
            BookPanel::Request(left_,B::Action::DeleteFile,Item,Old);
            QTRY_VERIFY2(Cancelled,qPrintable(View->notice_ + QString(" %1").arg(QFileInfo(Current.path_).size())));
            QVERIFY(Reader && right_->ToolTab(Reader) >= 0);
            const auto Reading = [&](int Seq) {
                emit Reader->Document()->bookChanged({{"version",1},{"volumeId",Current.id_},{"seq",Seq},
                    {"binding",hc::document::BookTestSurface::Binding(Reader->Document())},{"ready",true},
                    {"position",QJsonObject{{"page",Seq},{"pageCount",10},{"progress",Seq/10.}}}});
            };
            Reading(1);
            Reading(2);
            const auto Writes = store_->writes_.size();
            std::shared_ptr<void> Pin;
            int AtClose = -1;
            bool Released = false, Saved = false;
            QObject Monitor;
            connect(Reader->Document(),&hc::document::DocumentTab::bookReleased,&Monitor,[&](bool Closed) {
                Released = Closed;
                AtClose = int(store_->finds_.size());
                QTimer::singleShot(140,&Monitor,[&Pin] { Pin.reset(); });
                if (store_->committed_.isEmpty()) return;
                const auto* Value = std::get_if<SetReading>(&store_->committed_.last());
                Saved = Value && Value->reading_.position_.page_ == 2;
            });
            QTimer Accept;
            bool Confirmed = false;
            connect(&Accept,&QTimer::timeout,this,[&] {
                auto* Dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if (!Dialog) return;
                Accept.stop();
                Confirmed = true;
                if (!File.open(QIODevice::ReadWrite)) { Dialog->reject(); QFAIL("open"); }
                File.resize(12);
                File.close();
                // 닫기 신호 뒤에 압축 작업자가 잠시 더 잡고 있는 파일을 흉내 낸다.
                auto Handle = CreateFileW(QDir::toNativeSeparators(Current.path_).toStdWString().c_str(),GENERIC_READ,
                    FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
                if (Handle == INVALID_HANDLE_VALUE) { Dialog->reject(); QFAIL("reader pin"); }
                Pin.reset(Handle,[](void* H) { CloseHandle(H); });
                Dialog->accept();
            });
            Accept.start(10);
            BookPanel::Request(left_,B::Action::DeleteFile,Item,Old);
            QTRY_VERIFY(Confirmed);
            QTRY_VERIFY(View->notice_.contains("삭제하지 않았습니다"));
            QCOMPARE(QFileInfo(Current.path_).size(),12);
            QVERIFY(Released && Saved);
            QVERIFY(!Pin && store_->finds_.size() > AtClose);
            QVERIFY(!Reader || right_->ToolTab(Reader) < 0);
            QCOMPARE(store_->writes_.size(),Writes+1);
            View->notice_.clear();
            BookPanel::Request(left_,B::Action::DeleteFile,Item,Old);
            QTRY_VERIFY(View->notice_.contains("삭제하지 않았습니다"));
            const auto Before = store_->finds_.size();
            Old.id_ = "missing";
            for (auto Action : {B::Action::OpenFolder,B::Action::Separate,B::Action::Edit,B::Action::DeleteFile})
                BookPanel::Request(left_,Action,Item,Old);
            QCOMPARE(store_->finds_.size(),Before+4);
            QTRY_VERIFY(View->notice_.contains("현재 위치"));
            store_->failure_ = "rate-failed";
            emit Shelf->changeRequested(Rate{Item.id_,1});
            QTRY_VERIFY(View->notice_.contains("rate-failed"));
            store_->failure_.clear();
        }

        void commandState(CommandUiBridge* Bridge)
        {
            const QStringList Ids{"hc.file.edit","hc.file.delete","hc.viewer.open","hc.navigate.open",
                                  "hc.viewer.quick","hc.viewer.fullscreen","hc.panel.toggleSolo"};
            BookPanel::RestoreCommands(Bridge,nullptr);
            QMap<QString,bool> Previous;
            for (const auto& Id : Ids) {
                QVERIFY2(Bridge->Action(Id),qPrintable(Id));
                Previous[Id] = Bridge->Action(Id)->isEnabled();
            }
            for (bool Enabled : {true,false}) {
                for (const auto& Id : Ids) Bridge->Action(Id)->setEnabled(Enabled);
                BookPanel::UpdateCommands(left_,Bridge);
                for (const auto& Id : Ids) {
                    auto* A = Bridge->Action(Id);
                    QVERIFY2(!A->isEnabled(),qPrintable(Id));
                    QSignalSpy Changed(A,&QAction::enabledChanged);
                    BookPanel::RestoreCommands(Bridge,left_);
                    BookPanel::UpdateCommands(left_,Bridge);
                    QCOMPARE(Changed.size(),0);
                }
                BookPanel::RestoreCommands(Bridge,nullptr);
                for (const auto& Id : Ids) QCOMPARE(Bridge->Action(Id)->isEnabled(),Enabled);
            }
            for (const auto& Id : Ids) Bridge->Action(Id)->setEnabled(Previous[Id]);
            BookPanel::UpdateCommands(left_,Bridge);
        }

        void scans(B::ShelfPage* Shelf, QLabel* Status)
        {
            auto Stopping = [Shelf] {
                for (auto* Button : Shelf->findChildren<QAbstractButton*>())
                    if (Button->text().contains("멈추기") && Button->isVisible()) return true;
                return false;
            };
            QVERIFY(BookPanel::Execute(left_,"hc.navigate.refresh"));
            QCOMPARE(store_->scans_.size(),3);
            ScanStatus Report;
            Report.running_ = true;
            for (int I=0; I<3; ++I) {
                Report.folder_ = B::fixtureSettings().folders_[I].path_;
                emit store_->scanChanged(store_->scans_[I],Report);
            }
            QVERIFY(Stopping());
            emit Shelf->actionRequested(B::Action::CancelScan,{});
            for (auto Id : store_->scans_) QVERIFY(store_->cancelled_.contains(Id));
            QTRY_VERIFY(!Stopping());
            QCOMPARE(Status->text(),QString("책 폴더 3곳 지켜보는 중 · 색인 정상"));
            emit Shelf->retryRequested(Report.folder_);
            const auto Request = store_->scans_.last();
            emit store_->scanChanged(Request,Report);
            QVERIFY(Stopping());
            emit store_->finished(Request,"scan-error");
            QVERIFY(!Stopping());
            QCOMPARE(Status->text(),QString("책 폴더 3곳 지켜보는 중 · 색인 정상"));
        }
        void targetFiles();
        void readers(bool Follow = false);
    };
}

void BookIntegration::targetFiles()
{
    QTemporaryDir Dir(root_ + "/files-XXXXXX");
    QVERIFY(Dir.isValid());
    QFile Text(Dir.filePath("source.txt"));
    QVERIFY(Text.open(QIODevice::WriteOnly));
    QCOMPARE(Text.write("book"),4);
    Text.close();
    QVERIFY(QDir(Dir.path()).mkdir("copies"));
    const auto Original = right_->CurrentTabIndex();
    QVERIFY(right_->AddTabOrTell());
    auto* Command = main_->findChild<QWidget*>("hc.commandLine");
    const bool Show = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject()["showCommandLine"].toBool(true);
    QTRY_COMPARE(Command->isVisible(),Show);
    auto* Model = right_->FolderModel();
    QVERIFY(Model);
    Model->SetProviderEnabled(true);
    right_->ChangeCurrentPath(QDir::toNativeSeparators(Dir.path()),{});
    auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
    const auto Find = [&] {
        for (int I=0; I<Model->rowCount(); ++I) {
            const auto Row = Model->index(I,0);
            if (Model->GetName(Row) == "source.txt") return Row;
        }
        return QModelIndex{};
    };
    QTRY_VERIFY(!Model->IsLoading() && Find().isValid());
    for (const auto& Id : QStringList{"hc.file.copy","hc.file.rename"}) {
        const bool Copy = Id == "hc.file.copy";
        const auto Name = Dir.filePath(Copy ? "copies/source.txt" : "renamed.txt");
        QTRY_VERIFY(!Model->IsLoading() && Find().isValid());
        panels_->SetActive(right_);
        hc::commands::CommandInvocation Request;
        Request.id_ = Id.toStdString();
        Request.context_ = Bridge->Capture(Find());
        Request.source_ = "inline";
        Request.permissions_.insert("file-write");
        Request.correlationId_ = QUuid::createUuid().toString(QUuid::Id128).toStdString();
        Request.parameters_["destination"] = Name.toStdString();
        QVERIFY(!Request.context_.tabId_.empty());
        QCOMPARE(Request.context_.selection_.size(),1);
        panels_->SetActive(left_);
        QCOMPARE(panels_->Active(),left_);
        auto Job = Copy ? Bridge->Dispatch(Id,{{"destination",Dir.filePath("copies")}},"ui",Find())
            : Bridge->DispatchInvocation(std::move(Request));
        QTRY_VERIFY(Job.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready);
        const auto Done = Job.get();
        QVERIFY2(Done.HasValue(),Done.HasValue() ? "" : Done.Failure().code_.c_str());
        QVERIFY(!Done.Value().jobId_.empty());
        const auto& Jobs = Bridge->FileJobs()->Scheduler();
        const auto Snapshot = [&] { return Jobs.Snapshot(Done.Value().jobId_).Value(); };
        QTRY_VERIFY_WITH_TIMEOUT(hc::operations::IsTerminal(Snapshot().state_) || Snapshot().interaction_,10000);
        auto Result = Snapshot();
        QVERIFY2(Result.state_ == hc::operations::JobState::Completed,Result.error_ ? Result.error_->code_.c_str() : hc::operations::StateName(Result.state_));
        QCOMPARE(QFileInfo(Name).size(),4);
        QFile Out(Name);
        QVERIFY(Out.open(QIODevice::ReadOnly));
        QCOMPARE(Out.readAll(),QByteArray("book"));
    }
    QVERIFY(!QFile::exists(Text.fileName()));
    right_->CloseTab();
    QTRY_COMPARE(right_->CurrentTabIndex(),Original);
    panels_->SetActive(left_);
}

void BookIntegration::readers(bool Follow)
{
    using namespace hc::document;
    BookTestSurface::Documents(main_);
    const auto Art = store_->images_;
    auto* Shelf = BookPanel::Current(left_)->findChild<B::ShelfPage*>();
    if (Follow) previewStub_ = connect(right_,&CmpPanel::sigNavigationStateChanged,right_,[Panel=right_] {
        if (auto* Page = Panel->Document(); Page && Page->property("hc.book.preview").toBool())
            BookTestSurface::Prepare(Page->Document());
    });
    const auto Boards = Follow ? QStringList{"Follow"} : QStringList{"Main","Webtoon","Pdf","VolEnd"};
    for (const auto& Board : Boards) {
        const bool Web = Follow || Board == "Webtoon", Pdf = Board == "Pdf", End = Board == "VolEnd";
        auto Item = B::findWork(store_->listing_,Web ? "cat" : Pdf ? "net" : "moon");
        auto Part = *Selected(Item);
        if (End) {
            Part.id_ = "moon:end";
            Part.path_ = root_ + "/end.cbz";
            Part.reading_.position_.page_ = 185;
            for (auto& V : Item.volumes_) if (V.id_ == Item.currentVolumeId_) V = Part;
            Item.currentVolumeId_ = Part.id_;
        }
        const int Count = Part.reading_.position_.pageCount_, Start = Part.reading_.position_.page_;
        const auto Folder = root_ + "/" + Board;
        QVERIFY(QDir().mkpath(Folder));
        TextInput Input;
        Input.viewId_ = Pdf ? "pdf" : "image";
        Input.path_ = Pdf ? Folder + "/sample.pdf" : Folder;
        if (Pdf) {
            QPdfWriter Writer(Input.path_);
            Writer.setResolution(72);
            const auto PageSize = QImage(Art + "/g-d24.png").size();
            Writer.setPageSize(PageSize.isEmpty() ? QPageSize(QPageSize::A4) : QPageSize(PageSize));
            Writer.setPageMargins(QMarginsF());
            QPainter Paint(&Writer);
            for (int I=0; I<Count; ++I) {
                if (I) QVERIFY(Writer.newPage());
                if (I == Start || I == Start+1)
                    Paint.drawImage(QRect(0,0,Writer.width(),Writer.height()),QImage(Art + (I==Start ? "/g-d24.png" : "/g-d25.png")));
            }
            Paint.end();
            QFile File(Input.path_);
            QVERIFY(File.open(QIODevice::ReadOnly));
            Input.bytes_ = File.readAll();
        } else {
            for (int I=0; I<Count; ++I) {
                auto Path = QDir(Folder).filePath(QString("%1.png").arg(I+1,3,10,QChar('0')));
                QImage Image;
                if (!Art.isEmpty() && (I == Start || I == Start+1 || !I)) {
                    const auto Name = Web ? (I == Start ? "w1.jpg" : "g-w2.png") : !I ? "c-moon3.png" : I == Start ? "g-p36.png" : "g-p37.png";
                    Image.load(Art + "/" + Name);
                }
                if (Image.isNull()) { Image = QImage(180,Web ? 1152 : 270,QImage::Format_RGB32); Image.fill(Qt::white); }
                QVERIFY(Image.save(Path));
            }
            const auto Opened = OpenImageBook(Folder);
            QVERIFY(Opened.HasValue());
            Input.book_ = Opened.Value();
            Input.image_ = QImage(Input.book_->pages_[0].file_);
        }
        const auto Before = right_->TabCount();
        auto Pick = Shelf->Capture();
        Pick.selection_ = {Item.id_,End ? "moon:3" : Part.id_};
        Shelf->Restore(Pick);
        if (Follow) {
            Pick.view_ = View::List;
            Shelf->Restore(Pick);
            panels_->SetActive(left_);
            Shelf->SetFollow(true);
            QTRY_VERIFY(right_->Document());
        }
        else if (!End) Shelf->actionRequested(B::Action::Resume,{Item.id_,Part.id_});
        else BookPanel::Open(right_,Item,Part);
        QCOMPARE(right_->TabCount(),Before+1);
        auto* Page = right_->Document();
        QVERIFY(Page && Page->book_);
        QCOMPARE(BookTestSurface::WantsFocus(Page->Document()),!Follow);
        const auto Writes = store_->writes_.size();
        auto* Pane = new DocumentViewPane;
        auto Config = BookTestSurface::Attach(Page->Document(),Pane,Part.bytes_);
        QCOMPARE(Config["volumeId"].toString(),Part.id_);
        Pane->setProperty("hc.compactPreview",true);
        Pane->setProperty("hc.documentTab",true);
        QVERIFY(Pane->Load(Input,false,false));
        Pane->show();
        QVERIFY(Pane->Execute({{"action","book.configure"},{"book",Config}})["accepted"].toBool());
        QTRY_VERIFY_WITH_TIMEOUT(Pane->ViewState()["book"].toObject()["ready"].toBool(),10000);
        if (Web) {
            QTRY_VERIFY(Pane->findChild<QWidget*>("book.previous") && Pane->findChild<QWidget*>("book.previous")->isEnabled());
            QVERIFY(Pane->findChild<QWidget*>("book.next")->isEnabled());
        }
        if (Follow) {
            QVERIFY(Config["preview"].toBool());
            QCOMPARE(Config["position"].toObject()["page"].toInt(),22);
            QCOMPARE(panels_->Active(),left_);
            QVERIFY(shot(Board));
            auto& Theme = fm::style::ThemeManager::instance();
            Theme.setScheme(fm::style::ThemeManager::Scheme::Dark);
            QVERIFY(shot("FollowDark"));
            Theme.setScheme(fm::style::ThemeManager::Scheme::Light);
            QCOMPARE(store_->writes_.size(),Writes);
            QCOMPARE(right_->Document()->StatusLeft(),QString("23 / 84화"));
            const auto Id = right_->DescribeTab(right_->CurrentTabIndex()).id_;
            Shelf->actionRequested(B::Action::Resume,Pick.selection_);
            QCOMPARE(right_->Document(),Page);
            QCOMPARE(right_->DescribeTab(right_->CurrentTabIndex()).id_,Id);
            QVERIFY(!Page->property("hc.book.preview").toBool());
            QVERIFY(BookTestSurface::Binding(Page->Document()) != Config["binding"].toString());
            QCOMPARE(right_->CaptureWorkspace().tabs_.size(),Before+1);
            auto Reading = Pane->ViewState()["book"].toObject();
            Reading["binding"] = BookTestSurface::Binding(Page->Document());
            emit Page->Document()->bookChanged(Reading);
            QTRY_VERIFY(store_->writes_.size() > Writes);
            Shelf->SetFollow(false);
            panels_->SetActive(left_);
            Shelf->SetFollow(true);
            QTest::qWait(220);
            QCOMPARE(right_->TabCount(),Before+1);
            QCOMPARE(right_->Document(),Page);
            Shelf->SetFollow(false);
            QCOMPARE(right_->Document(),Page);
            right_->CloseToolTab(Page);
            QTRY_COMPARE(right_->TabCount(),Before);
            continue;
        }
        BookPanel::Open(right_,Item,Part);
        QCOMPARE(right_->TabCount(),Before+1);
        QCOMPARE(right_->Document(),Page);
        QCOMPARE(right_->DescribeTab(right_->CurrentTabIndex()).bookView_["hc.book.volumeId"].toString(),Part.id_);
        if (End) Pane->Execute({{"action","reading.next"}});
        // 포커스 통지 도중 고른 패널이 바뀌더라도 이전 막대를 즉시 지우면 안 된다.
        QPointer<QWidget> PreviousBar = main_->findChild<QWidget*>("hc.functionBar");
        QVERIFY(PreviousBar);
        panels_->SetActive(right_);
        QCOMPARE(panels_->Active(),right_);
        QVERIFY(PreviousBar);
        QVERIFY(shot(Board));
        QCOMPARE(panels_->Active(),right_);
        auto* Keys = main_->findChild<QWidget*>("hc.functionBar");
        QVERIFY(Keys);
        QCOMPARE(Keys->findChildren<QPushButton*>().size(),9);
        auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
        QTRY_VERIFY(Bridge->Action("hc.book.edit")->isEnabled());
        QVERIFY(Keys->findChild<QWidget*>("hc.document.hc.book.edit")->isEnabled());
        QTRY_COMPARE(Bridge->Action("hc.book.bookmark")->isEnabled(),!Pdf);
        QCOMPARE(Keys->findChild<QWidget*>("hc.document.hc.book.bookmark")->isEnabled(),!Pdf);
        QVERIFY2(Page->StatusRight().contains(Web ? "1.12 GB" : Pdf ? "38.6 MB" : "214 MB"),qPrintable(Page->StatusRight()));
        if (Pdf) {
            QVERIFY(Bridge->ExecuteCommand("hc.file.edit"));
            QTRY_VERIFY(main_->findChild<B::MetadataDialog*>());
            auto* Dialog = main_->findChild<B::MetadataDialog*>();
            QVERIFY(Dialog && Dialog->isVisible());
            Dialog->reject();
        }
        if (End) {
            const auto Index = right_->CurrentTabIndex();
            const auto Id = right_->DescribeTab(Index).id_;
            const auto PreviousBinding = Config["binding"].toString();
            BookTestSurface::DelayedAck(Page->Document());
            Page->book_->action_("book.step",1);
            QTest::qWait(40);
            QCOMPARE(right_->Document(),Page);
            QTRY_VERIFY(right_->Document() && right_->Document() != Page && right_->Document()->book_);
            QCOMPARE(right_->CurrentTabIndex(),Index);
            QCOMPARE(right_->TabCount(),Before+1);
            QCOMPARE(right_->DescribeTab(Index).id_,Id);
            QCOMPARE(right_->Document()->book_->Part().id_,QString("moon:4"));
            QVERIFY(right_->Document()->book_->View()["hc.book.volumeId"].toString() != Part.id_);
            QVERIFY(BookTestSurface::WantsFocus(right_->Document()->Document()));
            const auto NextBinding = BookTestSurface::Binding(right_->Document()->Document());
            QVERIFY(!NextBinding.isEmpty() && NextBinding != PreviousBinding);
        }
        if (Board == "Main") {
            auto& Theme = fm::style::ThemeManager::instance();
            Theme.setScheme(fm::style::ThemeManager::Scheme::Dark);
            QVERIFY(shot("MainDark"));
            Theme.setScheme(fm::style::ThemeManager::Scheme::Light);
            auto Pending = store_->listing_;
            for (int I = 9; I < Pending.works_.size(); ++I)
                for (auto& V : Pending.works_[I].volumes_) V.availability_ = Availability::Pending;
            Shelf->SetListing(Pending);
            ScanStatus Scan;
            Scan.running_ = true;
            Scan.folder_ = B::fixtureSettings().folders_[1].path_;
            Scan.found_ = 52;
            Scan.processed_ = 31;
            emit store_->scanChanged(45,Scan);
            QVERIFY(shot("Scan"));
            Scan.running_ = false;
            Scan.indexed_ = true;
            emit store_->scanChanged(45,Scan);
            Shelf->SetListing(store_->listing_);
            QCOMPARE(Page->Header(),QString("달빛 식당 3"));
            const auto Saved = right_->CaptureWorkspace(right_->CurrentTabIndex()).tabs_.first();
            QCOMPARE(CmpPanel::ToolTitle(Saved),Page->Header());
            QVERIFY(!CmpPanel::PlaceIcon(Saved,right_).isNull());
            const auto Index = right_->CurrentTabIndex();
            right_->SetTabLock(Index,hc::workspace::TabLockKind::Closed);
            right_->RequestCloseTab(Index);
            auto* Notice = right_->findChild<QWidget*>("hc.tabLockNotice");
            auto* Bar = right_->findChild<QWidget*>("hc.books.layout");
            QVERIFY(Notice && Bar);
            QTRY_VERIFY(Notice->isVisible() && Notice->y() >= Bar->geometry().bottom());
            right_->ClearLockNotice();
            right_->SetTabLock(Index,hc::workspace::TabLockKind::None);
            QVERIFY2(main_->windowTitle().startsWith("달빛 식당 3권"),qPrintable(main_->windowTitle()));
            for (auto* Panel : {left_,right_}) {
                panels_->SetActive(Panel);
                QVERIFY(Bridge->PressSoloKey(true));
                QTRY_VERIFY(main_->Solo()->Active() && main_->Solo()->IsHidden(left_) && !main_->Solo()->IsHidden(right_));
                QVERIFY(Bridge->PressSoloKey(true));
                QTRY_VERIFY(!main_->Solo()->Active());
                panels_->SetActive(Panel);
                QVERIFY(Bridge->ExecuteCommand("hc.viewer.fullscreen"));
                QTRY_VERIFY(main_->Solo()->Fullscreen().Active());
                QCOMPARE(main_->Solo()->Fullscreen().PreviewPanel(),right_);
                QVERIFY(Bridge->ExecuteCommand("hc.viewer.fullscreen"));
                QTRY_VERIFY(!main_->Solo()->Fullscreen().Active());
                main_->resize(1920,1000);
            }
            Shelf->SetLayout(Layout::ReadWide);
            QVERIFY(shot("ReadWide"));
            Shelf->SetLayout(Layout::Both);
        }
    }
}

void MultiWindowBooksUi(QMainUI* Main)
{
    using namespace hc::document;
    auto& App = Main->Windows();
    auto& Bridge = App.Commands();
    auto* Home = Bridge.For(Main);
    QVERIFY(Home && Home->Workspaces());
    auto* Files = Main->Panels()->Active();
    const QStringList Ids{"hc.file.edit","hc.file.delete","hc.navigate.open","hc.viewer.quick","hc.viewer.fullscreen"};
    const auto States = [&](CommandWindow* Window) {
        QList<bool> Values;
        for (const auto& Id : Ids) if (auto* Action = Window->Action(Id)) Values << Action->isEnabled();
        return Values;
    };
    QTRY_VERIFY(Home->property("hc.booksActive").isValid());
    const auto Original = States(Home);
    QCOMPARE(Original.size(),Ids.size());
    const auto Root = hc::settings::Paths().directory_;
    QPointer<BookService> Previous = BookService::Existing();
    auto* Store = new FakeStore(qApp);
    auto* Service = new BookService({Root,Root+"/covers",true},{},qApp,Store);
    BookService::UseForTests(Service);
    const auto Reset = qScopeGuard([&] { BookService::UseForTests(Previous); });
    hc::ui::workspace::CreateRequest Request;
    Request.kind_ = hc::ui::workspace::Template::Books;
    Request.name_ = "Books";
    Request.icon_ = "book";
    Request.withFiles_ = Request.resumeLast_ = false;
    auto Space = Home->Workspaces()->Fill(Request);
    for (auto& Panel : Space.panels_) for (auto& Tab : Panel.tabs_)
        Tab.location_ = {hc::storage::LocatorKind::Local,QDir::toNativeSeparators(Root).toStdString()};
    auto* Added = Main->Workspaces()->Add(Space);
    QVERIFY(Added && Main->Workspaces()->Switch(Added->Id()));
    auto* Set = Added->Panels();
    auto* Left = Set->At(0);
    auto* Right = Set->At(1);
    auto* Book = BookPanel::Current(Left);
    QVERIFY(Book && BookPanel::Current(Right));
    auto* Shelf = Book->findChild<B::ShelfPage*>();
    QVERIFY(Shelf);
    QTRY_COMPARE(States(Home),QList<bool>(Ids.size(),false));
    QPointer<QMainUI> Other = App.Detach(Added->Id(),Main);
    QVERIFY(Other);
    auto* Books = Bridge.For(Other);
    QVERIFY(Books && Books != Home);
    QCOMPARE(Bridge.For(Book),Books);
    QTRY_COMPARE(States(Home),Original);
    QTRY_VERIFY(Home->property("hc.book.commands").toMap().isEmpty());
    QTRY_COMPARE(States(Books),QList<bool>(Ids.size(),false));

    Store->listing_ = B::fixture();
    for (auto& Work : Store->listing_.works_) for (auto& V : Work.volumes_)
        V.path_ = Root + "/" + QString(V.id_).replace(':','-') + ".cbz";
    emit Store->changed(++Store->listing_.revision_,{});
    QTRY_VERIFY(Books->Action("hc.viewer.quick")->isEnabled());
    auto Pick = Shelf->Capture();
    Pick.selection_ = {"moon","moon:3"};
    Shelf->Restore(Pick);
    QTRY_COMPARE(States(Books),(QList<bool>{true,true,true,true,false}));
    QPointer<DocumentTabs> Tabs = BookTestSurface::Documents(Other);
    QVERIFY(Tabs && Tabs->parent() == &App);
    auto* Controller = Tabs->findChild<QtPluginViewerController*>();
    QVERIFY(Controller);
    {
        CommandScope Scope(Bridge,{Home});
        QVERIFY(Bridge.ExecuteFrom(Book,"hc.navigate.open"));
    }
    QPointer<CDocumentPage> Page = Right->Document();
    QVERIFY(Page && Page->book_);
    BookTestSurface::Prepare(Page->Document());
    const auto Token = BookTestSurface::Binding(Page->Document());
    QVERIFY(!Token.isEmpty());
    QCOMPARE(Page->book_->Part().id_,QString("moon:3"));
    QTRY_VERIFY(Books->Action("hc.viewer.fullscreen")->isEnabled());
    QCOMPARE(Set->Active(),Right);
    {
        CommandScope Scope(Bridge,{Home});
        QVERIFY(Bridge.ExecuteFrom(Page,"hc.panel.focusLeft"));
        QTRY_COMPARE(Set->Active(),Left);
        QCOMPARE(Main->Panels()->Active(),Files);
        QTest::keyClick(Book,Qt::Key_F11);
        QTRY_VERIFY(Other->Solo()->Fullscreen().Active());
        QVERIFY(!Main->Solo()->Fullscreen().Active());
    }
    QCOMPARE(App.Merge(Added->Id(),Main),Main);
    QTRY_VERIFY(!Other);
    QVERIFY(Tabs && Page && App.DocumentsIfCreated() == Tabs);
    QCOMPARE(Page->window(),Main);
    QCOMPARE(Bridge.For(Page),Home);
    QCOMPARE(BookTestSurface::Binding(Page->Document()),Token);
    QVERIFY(!Main->Solo()->Fullscreen().Active());
    QTRY_VERIFY(Home->Action("hc.viewer.fullscreen")->isEnabled());
    QVERIFY(Bridge.ExecuteFrom(Book,"hc.panel.toggleSolo"));
    QVERIFY(Main->Solo()->Active() && Main->Solo()->IsHidden(Left));
    QVERIFY(Bridge.ExecuteFrom(Page,"hc.viewer.fullscreen"));
    QVERIFY(Main->Solo()->Fullscreen().Active());
    Other = App.Detach(Added->Id(),Main);
    QVERIFY(Other && Other->Solo()->Active() && Other->Solo()->IsHidden(Left));
    QVERIFY(!Main->isFullScreen() && !Other->Solo()->Fullscreen().Active());
    QTRY_COMPARE(States(Home),Original);
    QVERIFY(Main->close());
    QTRY_COMPARE(App.All().size(),1);
    QCOMPARE(App.Recent(),Other.data());
    QVERIFY(Page && Tabs && App.DocumentsIfCreated() == Tabs);
    QCOMPARE(Tabs->findChild<QtPluginViewerController*>(),Controller);
    QCOMPARE(Right->Document(),Page.data());
    QCOMPARE(BookTestSurface::Binding(Page->Document()),Token);
    QVERIFY(Bridge.ExecuteFrom(Page,"hc.viewer.fullscreen"));
    QTRY_VERIFY(Other->isFullScreen());
    QVERIFY(Bridge.ExecuteFrom(Page,"hc.viewer.fullscreen"));
    QVERIFY(Bridge.ExecuteFrom(Page,"hc.panel.toggleSolo"));
    QTRY_VERIFY(!Other->Solo()->Active() && Left->isVisible());
}

int RunBookIntegration(int Argc, char** Argv)
{
    BookIntegration Tests;
    return QTest::qExec(&Tests,Argc,Argv);
}

#include "tstBookIntegration.moc"
