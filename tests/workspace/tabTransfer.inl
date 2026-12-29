    void checkPanelMoveTabUi_data()
    {
        QTest::addColumn<QString>("kind");
        for (const auto* Kind : {"folder", "batch", "split", "sleep", "manager", "terminal", "registry", "audio", "document"})
            QTest::newRow(Kind) << QString::fromLatin1(Kind);
    }

    void checkPanelMoveTabUi()
    {
        QFETCH(QString, kind);
        using namespace hc::ui::workspace;
        hc::tests::PanelHarness H(main_);
        QVERIFY(H.Prepare());
        auto* Set = H.Set();
        auto* L = H.At(0);
        auto* R = H.At(1);
        const auto Left = L->TabIds().first();
        const auto Right = R->TabIds().first();
        if (kind == "terminal") { checkTerminalParent(L, R); return; }
        if (kind == "document") { checkViewerParent(L, R); return; }
        if (kind == "folder") {
            L->RenameTab(0, "보관", 3);
            L->SetTabLock(0, hc::workspace::TabLockKind::Closed);
            auto* Original = H.Grid(0);
            QVERIFY(Original && H.Focus(0, "second.txt"));
            const auto Row = H.Source(Original->BaseView()->focusedRow().modelIndex(0));
            const auto Item = H.Model(0)->GetFileInfo(Row);
            QVERIFY(Item && Item->storageEntry_);
            const auto Key = hc::workspace::SelectionKey(*Item->storageEntry_);
            Original->RestoreSelection({Key}, Key);
            QTRY_VERIFY(Original->CaptureSelection().contains(Key));
            const auto Before = L->CaptureWorkspace(0).tabs_.first();
            QVERIFY(L->MoveCurrentTabTo(R));
            QCOMPARE(L->TabCount(), 1);
            QVERIFY(L->FindTab(Left) < 0);
            QCOMPARE(R->TabIds(), QStringList({Right, Left}));
            QCOMPARE(R->GetFocusView(1), Original);
            const auto After = R->CaptureWorkspace(1).tabs_.first();
            QCOMPARE(After.name_, Before.name_);
            QCOMPARE(After.color_, 3);
            QCOMPARE(After.lock_.kind_, Before.lock_.kind_);
            QCOMPARE(After.selection_, Before.selection_);
            QCOMPARE(After.focus_, Before.focus_);
            QCOMPARE(After.view_["columnOrderV2"], Before.view_["columnOrderV2"]);
            QCOMPARE(After.historyIndex_, Before.historyIndex_);
            QCOMPARE(After.history_.size(), Before.history_.size());
            QVERIFY(R->CopyTabTo(L, 1, 0));
            QVERIFY(H.Loaded(L));
            const auto Copy = L->CaptureWorkspace(0).tabs_.first();
            QVERIFY(Copy.id_ != Left);
            QCOMPARE(Copy.name_, Before.name_);
            QCOMPARE(Copy.color_, 3);
            QVERIFY(Copy.selection_.isEmpty());
            QCOMPARE(Copy.lock_.kind_, hc::workspace::TabLockKind::None);
            return;
        }
        if (kind == "batch") {
            QVERIFY(H.Room(R, hc::workspace::Edge::Bottom));
            auto* C = H.Split(R, hc::workspace::Edge::Bottom, "batch");
            QVERIFY(C);
            QVERIFY(C->AddTab());
            auto* Tool = new CViewT;
            QVERIFY(C->OpenToolTab(Tool, "도구") >= 0);
            const auto Ids = C->TabIds();
            const auto Before = H.Shape();
            const int Front = C->CurrentTabIndex();
            auto* Parent = Tool->parentWidget();
            const auto Closed = main_->Tabs()->ClosedTabs().size();
            CTabTransfer::failAfterForTest_ = 3;
            const auto Error = CTabTransfer::Merge(C, L, Ids);
            CTabTransfer::failAfterForTest_ = 0;
            QVERIFY(!Error.isEmpty());
            QCOMPARE(H.Shape(), Before);
            QCOMPARE(C->CurrentTabIndex(), Front);
            QCOMPARE(Tool->parentWidget(), Parent);
            QCOMPARE(C->GetFocusView(Front), Tool);
            const auto Moved = CTabTransfer::Merge(C, L, Ids);
            QVERIFY2(Moved.isEmpty(), qPrintable(Moved));
            QCOMPARE(Set->Count(), 2);
            QCOMPARE(L->TabIds().mid(1), Ids);
            QCOMPARE(L->GetFocusView(L->CurrentTabIndex()), Tool);
            QCOMPARE(main_->Tabs()->ClosedTabs().size(), Closed);
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            QVERIFY(L->isAncestorOf(Tool));
            QVERIFY(L->CloseToolTab(Tool));
            C = H.Split(R, hc::workspace::Edge::Bottom, "again");
            QVERIFY(C);
            auto General = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject();
            auto Settings = hc::workspace::ReadSettings(General);
            const auto Rule = [&](const QString& Value) {
                Settings.lastTab_ = Value;
                hc::workspace::WriteSettings(General, Settings);
                hc::settings::AppSettings().Put(hc::settings::Section::General, General);
            };
            Rule("newTab");
            QVERIFY(C->MoveCurrentTabTo(R));
            QCOMPARE(Set->Count(), 3);
            QCOMPARE(C->TabCount(), 1);
            Rule("closeWhenThree");
            QVERIFY(C->MoveCurrentTabTo(R));
            QCOMPARE(Set->Count(), 2);
            return;
        }
        if (kind == "split") {
            QVERIFY(H.Room(R, hc::workspace::Edge::Bottom));
            const auto Before = H.Shape();
            const auto Closed = main_->Tabs()->ClosedTabs().size();
            CTabTransfer::Plan Request{{"work", L->Id(), Left, "work", R->Id(), SendMode::Move, -1, hc::workspace::Edge::Bottom}};
            CTabTransfer::failAfterForTest_ = 1;
            const auto Error = CTabTransfer::Apply(Set, Set, Request);
            CTabTransfer::failAfterForTest_ = 0;
            QVERIFY(Error.contains("시험용"));
            QCOMPARE(H.Shape(), Before);
            QCOMPARE(Set->Active(), L);
            QCOMPARE(main_->Tabs()->ClosedTabs().size(), Closed);
            return;
        }
        if (kind == "sleep") {
            hc::workspace::Panel Sleeping;
            Sleeping.id_ = "there";
            QVERIFY(QDir().mkpath(H.Path("file")));
            Sleeping.tabs_.append(H.Tab("file"));
            CTabTransfer::Plan Request{{"work", L->Id(), Left, "sleep", Sleeping.id_}};
            bool Opened = false;
            const auto Fail = [&]() -> CPanelSet* { Opened = true; return nullptr; };
            CTabTransfer::failAfterForTest_ = 1;
            const auto Error = CTabTransfer::SendTo(Set, &Sleeping, Request, Fail);
            CTabTransfer::failAfterForTest_ = 0;
            QVERIFY(!Error.isEmpty() && !Opened);
            QCOMPARE(Sleeping.tabs_.size(), 1);
            QCOMPARE(L->TabIds().first(), Left);
            QVERIFY(CTabTransfer::SendTo(Set, &Sleeping, Request, Fail).isEmpty());
            QVERIFY(!Opened);
            QCOMPARE(Sleeping.tabs_.last().id_, Left);
            QCOMPARE(L->FindTab(Left), -1);
            auto* Page = new CViewT;
            QVERIFY(R->OpenToolTab(Page, "live") >= 0);
            Request.route_.panel_ = R->Id();
            Request.route_.tab_ = R->TabIds().at(R->CurrentTabIndex());
            QVERIFY(!CTabTransfer::SendTo(Set, &Sleeping, Request, Fail).isEmpty());
            QVERIFY(Opened && R->isAncestorOf(Page));
            CPanelTree Tree(main_);
            Tree.hide();
            CPanelSet Second(&Tree);
            QVERIFY(Second.Create(hc::workspace::PanelLayout::Make(hc::workspace::PanelLayout::Preset::One, {"there"}),
                                  {{"there", {}, "panel-test"}}));
            auto* To = Second.At(0);
            To->RestoreWorkspace({{H.Tab("file")}, 0});
            QVERIFY(CTabTransfer::SendTo(Set, &Sleeping, Request, [&] { return &Second; }).isEmpty());
            QVERIFY(To->isAncestorOf(Page) && !R->isAncestorOf(Page));
            QCOMPARE(To->GetFocusView(To->CurrentTabIndex()), Page);
            QCOMPARE(Sleeping.tabs_.size(), 2);
            QVERIFY(To->MoveCurrentTabTo(R));
            QVERIFY(R->CloseToolTab(Page));
            return;
        }
        if (kind == "manager") {
            auto* Manager = main_->Workspaces();
            auto* Commands = main_->Tabs()->Commands();
            QVERIFY(Manager && Commands);
            const auto First = Manager->Current()->Id();
            QCOMPARE(Commands->Workspace(), First);
            const int Count = Manager->Count();
            QString Last;
            const auto Restore = qScopeGuard([&] {
                Manager->Switch(First);
                if (!Last.isEmpty() && Manager->Remove(Last)) Manager->Discard(Last);
            });
            const CPanelCommands::Route New{First, L->Id(), Left, {}, {}, SendMode::Move, -1, {}, true};
            CTabTransfer::failAfterForTest_ = 1;
            const bool Failed = !Commands->Send(New);
            CTabTransfer::failAfterForTest_ = 0;
            QVERIFY(Failed);
            QCOMPARE(Manager->Count(), Count);
            QCOMPARE(L->FindTab(Left), 0);
            QVERIFY(Commands->Send(New));
            QCOMPARE(Manager->Count(), Count + 1);
            auto* Page = Manager->Pages().last();
            Last = Page->Id();
            QVERIFY(!Page->IsBuilt());
            const auto Saved = Page->Capture();
            QCOMPARE(Saved.panels_.first().tabs_.size(), 1);
            QCOMPARE(Saved.panels_.first().tabs_.first().id_, Left);
            QCOMPARE(L->FindTab(Left), -1);
            auto* View = new CViewT;
            QVERIFY(R->OpenToolTab(View, "live") >= 0);
            const auto Live = R->TabIds().at(R->CurrentTabIndex());
            QVERIFY(Commands->Send({First, R->Id(), Live, Last, Saved.activePanel_}));
            QVERIFY(Page->IsOpened());
            QCOMPARE(Manager->Current()->Id(), First);
            auto* Target = Page->Panel(Saved.activePanel_);
            QVERIFY(Target && Target->isAncestorOf(View));
            QCOMPARE(Target->TabIds(), QStringList({Left, Live}));
            QVERIFY(Commands->Send({First, R->Id(), Right, Last, Saved.activePanel_, SendMode::Follow}));
            QCOMPARE(Manager->Current(), Page);
            QCOMPARE(Target->TabIds(), QStringList({Left, Live, Right}));
            QVERIFY(Target->CloseToolTab(View));
            return;
        }
        if (kind == "registry") {
            using namespace hc::registry;
            WinRegistryBackend Backend;
            const auto Base = RegistryLocation::Parse("HKCU\\Software\\HyperCommanderTests").value();
            QCOMPARE(Backend.Create(Base), quint32(0));
            const auto Key = Base.Child("tab-move-" + QUuid::createUuid().toString(QUuid::WithoutBraces));
            QCOMPARE(Backend.Create(Key), quint32(0));
            QPointer<CRegistryDetailView> Detail;
            const auto Cleanup = qScopeGuard([&] {
                if (Detail) Detail->Editor()->Discard();
                Backend.DeleteKey(Key);
            });
            const auto Original = RegistryValueCodec::EncodeText(REG_SZ, "original").value;
            QCOMPARE(Backend.Write(Key, {"input", REG_SZ, Original}), quint32(0));
            QVERIFY(H.Room(R, hc::workspace::Edge::Bottom));
            auto* C = H.Split(R, hc::workspace::Edge::Bottom, "value");
            QVERIFY(C);
            auto* View = L->ShowRegistryView();
            QVERIFY(View && View->Navigate(Key.Path(), QString("input")));
            QTRY_COMPARE(View->CurrentSource().data(RegistryTreeModel::ValueNameRole).toString(), QString("input"));
            Detail = R->OpenRegistryDetailView(0, View);
            QVERIFY(Detail);
            auto* Field = Detail->Editor()->findChild<QLineEdit*>("hc.registry.text");
            QVERIFY(Field);
            QTRY_COMPARE(Field->text(), QString("original"));
            Field->setText("changed, not saved");
            Field->setCursorPosition(4);
            QVERIFY(Detail->Editor()->IsModified());
            const auto Draft = Detail->Editor()->CaptureInput();
            QVERIFY(R->MoveTabTo(C, 0));
            QVERIFY(C->isAncestorOf(Detail) && !R->isAncestorOf(Detail));
            QCOMPARE(Detail->Source(), View);
            QCOMPARE(Detail->Editor()->CaptureInput(), Draft);
            QVERIFY(L->MoveTabTo(R, 0));
            QCOMPARE(Detail->Source(), R->RegistryView());
            QCOMPARE(Detail->Editor()->CaptureInput(), Draft);
            QCOMPARE(Backend.Read(Key, "input").value.bytes, Original);
            Detail->Editor()->Discard();
            QVERIFY(C->CloseQuickView(C->CurrentTabIndex()));
            return;
        }
        if (kind == "audio") {
            auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
            QVERIFY(Bridge && Bridge->Audio());
            auto* Audio = Bridge->Audio();
            if (!Audio->IsAvailable()) QSKIP("VM audio backend unavailable");
            const auto Stop = qScopeGuard([&] { Audio->Stop(); });
            QVERIFY(H.Put(H.Folder(0) + "/move.wav", AudioWave(15000)));
            auto* Model = H.Model(0);
            const auto Track = [&] {
                for (int Row = 0; Row < Model->rowCount(); ++Row)
                    if (auto Item = Model->GetFileInfo(Model->index(Row, 0)); Item && Item->Name_ == "move.wav") return Model->index(Row, 0);
                return QModelIndex{};
            };
            QTRY_VERIFY_WITH_TIMEOUT(Track().isValid(), 10000);
            QVERIFY(Bridge->StartAudioPreview(L, Track()));
            QTRY_VERIFY(Audio->State() == hc::audio::SessionState::Playing && Audio->Position() > 0);
            const auto Before = Audio->Position();
            QVERIFY(L->MoveCurrentTabTo(R));
            QVERIFY(Audio->Position() >= Before);
            QTRY_VERIFY(Audio->Position() > Before);
            QVERIFY(Audio->State() == hc::audio::SessionState::Playing);
            qInfo() << "audio position" << Before << Audio->Position();
        }
    }

    void checkPanelDragUi()
    {
        hc::tests::PanelHarness H(main_);
        QVERIFY(H.Prepare());
        auto* L = H.At(0);
        auto* R = H.At(1);
        QVERIFY(H.Room(R, hc::workspace::Edge::Bottom));
        auto* Bar = L->TabStrip()->tabBar();
        const auto Middle = [&](int I) { return Bar->tabRect(I).center(); };
        const auto State = L->CaptureWorkspace(0).tabs_.first();
        // 막 열린 탭은 활성화될 때 임시 제목이 실제 폴더 이름으로 바뀐다. 누르기 전부터 같은 폭을 쓰도록 한다.
        const auto Add = [&](const QString& Name) {
            auto Tab = State;
            Tab.name_ = Name;
            return L->InsertTab(Tab, -1, false);
        };
        QVERIFY(Add("one") >= 0);
        QVERIFY(Add("two") >= 0);
        const auto Order = L->TabIds();
        QTRY_COMPARE(Bar->count(), 3);
        QVERIFY(H.Focus(0, "first.txt"));
        // 탭을 추가한 뒤 레이아웃이 정한 실제 위치에서 시작한다.
        QTest::qWait(250);
        QTRY_COMPARE(Bar->tabData(1).toString(), Order[1]);
        QTRY_COMPARE(QApplication::widgetAt(Bar->mapToGlobal(Middle(1))), Bar);
        QSignalSpy Reordered(Bar, &QTabBar::tabMoved);
        qInfo() << "before drag" << Order << Bar->tabRect(0) << Bar->tabRect(1) << Bar->tabRect(2);
        QVERIFY(hc::tests::NativeDrag(Bar, Middle(1), Bar, Middle(2) + QPoint(20, 0)));
        qInfo() << "after drag" << L->TabIds() << Reordered.count();
        for (int I = 0; I < Reordered.count(); ++I) qInfo() << "tabMoved" << Reordered.at(I);
        QTRY_COMPARE(L->TabIds(), QStringList({Order[0], Order[2], Order[1]}));
        bool Shown = false;
        const auto Observe = [&] {
            auto* Overlay = main_->findChild<hc::ui::workspace::TabDropOverlay*>();
            Shown = Overlay && Overlay->isVisible() && !Overlay->accessibleDescription().isEmpty();
            if (Shown) qInfo() << "center drop" << Overlay->accessibleDescription();
            H.Capture("panel-drop-center");
        };
        const auto Arrived = hc::tests::NativeDrag(Bar, Middle(1), R, R->rect().center(), Observe);
        qInfo() << "center arrived/overlay" << Arrived << Shown << R->TabIds();
        QVERIFY(Arrived && Shown);
        QTRY_COMPARE(R->TabIds().last(), Order[2]);
        QCOMPARE(L->FindTab(Order[2]), -1);
        auto* Other = R->TabStrip()->tabBar();
        QVERIFY(hc::tests::NativeDrag(Bar, Middle(1), Other, Other->tabRect(0).center() - QPoint(20, 0), {}, true));
        QTRY_COMPARE(R->TabCount(), 3);
        QVERIFY(L->FindTab(Order[1]) >= 0 && R->FindTab(Order[1]) < 0);
        QVERIFY(H.Room(R, hc::workspace::Edge::Bottom));
        // 오른쪽 아래에 다른 프로그램의 알림이 떠도 아래쪽 분할 영역에 닿는 지점.
        const QPoint Bottom(R->width() / 3, R->height() - 16);
        const auto AtEdge = [&] {
            auto* Mark = main_->findChild<hc::ui::workspace::TabDropOverlay*>();
            qInfo() << "bottom drop" << R->size() << R->mapFromGlobal(QCursor::pos())
                    << H.Set()->SplitProblem(R, hc::workspace::Edge::Bottom) << QToolTip::text()
                    << (Mark && Mark->isVisible() ? Mark->accessibleDescription() : QString());
            H.Capture("panel-drop-bottom");
        };
        QVERIFY(hc::tests::NativeDrag(Bar, Middle(1), R, Bottom, AtEdge));
        QTRY_COMPARE(H.Set()->Count(), 3);
        QCOMPARE(H.At(2)->TabIds(), QStringList({Order[1]}));
        QCOMPARE(L->TabIds(), QStringList({Order[0]}));

        // 단추 위에서 전환될 때까지 누른 채로 기다리고 새 화면의 패널 가운데에 놓는다.
        auto* Manager = main_->Workspaces();
        auto* Ui = TyStCommandMgr::GetInstance()->Bridge()->Workspaces();
        QVERIFY(Manager && Ui);
        auto* Button = qobject_cast<hc::ui::workspace::CWorkspaceButton*>(Ui->Button());
        QVERIFY(Button);
        const auto First = Manager->Current()->Id();
        auto New = CWorkspaceManager::Blank("끌기", {}, hc::workspace::PanelLayout::Preset::One);
        QVERIFY(QDir().mkpath(H.Path("drop")));
        New.panels_.first().tabs_ = {H.Tab("drop")};
        auto* Page = Manager->Add(New);
        QVERIFY(Page);
        const QString Last = Page->Id();
        const auto Restore = qScopeGuard([&] {
            Manager->Switch(First);
            if (Manager->Remove(Last)) Manager->Discard(Last);
            Ui->ApplySettings();
        });
        const auto Screen = main_->screen()->availableGeometry();
        if (main_->isMaximized()) main_->showNormal();
        for (const bool Wide : {true, false}) {
            if (Wide && Screen.width() < 1660) continue;
            QVERIFY(Manager->Switch(First));
            main_->resize(Wide ? 1640 : qMin(1230, Screen.width() - 30), qMin(main_->height(), Screen.height() - 30));
            main_->move(10, 10);
            Button->SetExpanded(true);
            QVERIFY(Manager->Switch(Last));
            auto* Target = Page->Panels()->Active();
            QTRY_VERIFY(Target && Target->isVisible());
            const auto Drop = Target->rect().center();
            QVERIFY(Manager->Switch(First));
            QVERIFY(L->InsertTab(State, -1, false) >= 0);
            const auto Dragged = L->TabIds().last();
            const QString Name = "hc.workspace.segment." + Last;
            QTest::qWait(300);
            auto* Segment = Button->findChild<QWidget*>(Name);
            QCOMPARE(bool(Segment && Segment->isVisible()), Wide);
            const QPoint Over = Wide ? Segment->mapTo(Button, Segment->rect().center()) : Button->rect().center();
            qInfo() << "workspace drag" << Wide << Screen << Bar->mapToGlobal(Middle(1)) << Button->mapToGlobal(Over);
            QVERIFY(Screen.contains(Button->mapToGlobal(Over)) && Screen.contains(Bar->mapToGlobal(Middle(1))));
            QSignalSpy Switches(Button, &hc::ui::workspace::CWorkspaceButton::hoverRequested);
            bool Listed = false, Switched = false;
            std::function<std::pair<QWidget*, QPoint>()> Via;
            if (!Wide) {
                const auto Entries = Ui->Entries();
                QCOMPARE(Entries.size(), 2);
                QCOMPARE(Entries.last().id_, Last);
                Via = [&]() -> std::pair<QWidget*, QPoint> {
                    auto* List = Button->findChild<QWidget*>("hc.workspace.dropList");
                    if (!List || !List->isVisible()) return {};
                    Listed = true;
                    H.Capture("panel-drop-list");
                    // 항목이 둘인 목록의 가운데가 두 행의 경계다.
                    return {List, List->rect().center() + QPoint(0, 16)};
                };
            }
            const auto Wait = [&] {
                Switched = Manager->Current() == Page;
                qInfo() << "workspace hover" << Wide << QCursor::pos() << Listed << Switches.size() << Switched;
                H.Capture(Wide ? "panel-drop-workspace" : "panel-drop-compact");
            };
            QVERIFY(hc::tests::NativeDrag(Bar, Middle(1), Button, Over, Wait, false, Target, Drop,
                                         hc::ui::workspace::CWorkspaceButton::DragDelay + 800, Via));
            QVERIFY(Wide || Listed);
            QVERIFY(Switched);
            QCOMPARE(Switches.size(), 1);
            QCOMPARE(Manager->Current(), Page);
            QTRY_VERIFY(Target->FindTab(Dragged) >= 0);
            QCOMPARE(L->FindTab(Dragged), -1);
            qInfo() << "workspace hover drop" << Wide << Dragged;
        }
    }

    void checkPanelCommandPathUi_data()
    {
        QTest::addColumn<QString>("kind");
        for (const auto* Kind : {"document", "archive", "registry", "environment", "comic"})
            QTest::newRow(Kind) << QString::fromLatin1(Kind);
    }

    void checkPanelCommandPathUi()
    {
        QFETCH(QString, kind);
        hc::tests::PanelHarness H(main_);
        QVERIFY(H.Prepare());
        auto* L = H.At(0);
        auto* R = H.At(1);
        auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
        auto* Line = main_->findChild<fm::ui::CommandLine*>("hc.commandLine");
        QVERIFY(Line);
        auto* Prompt = Line->findChild<QLabel*>();
        QVERIFY(Prompt);
        auto* Comics = Bridge->Comics();
        const auto Restore = qScopeGuard([&] {
            if (kind == "comic" && Comics && Comics->View()) R->CloseToolTab(Comics->View());
            if (R->HasSystemToolView()) R->HideSystemView();
            for (int I = R->TabCount() - 1; I >= 0; --I) if (R->Document(I)) R->CloseTabAt(I);
            // 아래 행에서 사라진 below 폴더나 7z를 다시 열지 않도록 임시 파일을 지우기 전에 빠져나온다.
            if (kind == "document" || kind == "archive") {
                auto* Panel = kind == "document" ? R : L;
                const auto Path = QCoreApplication::applicationDirPath();
                Panel->ChangeCurrentPath(Path, {});
                const bool Back = QTest::qWaitFor([&] {
                    auto* Files = hc::remote::test::PanelUser::Model(Panel);
                    return Files && !Files->IsLoading() && Files->CanUseSnapshot() && QDir(Panel->CurrentPath()) == QDir(Path);
                }, 10000);
                qInfo() << "command cleanup" << Back << Panel->CurrentPath();
                if (!Back && !QTest::currentTestFailed()) QTest::qFail("Command folder was not restored", __FILE__, __LINE__);
            }
        });
        const auto Submit = [&](const QString& Command) {
            Line->lineEdit()->setText(Command);
            main_->SubmitCommandLine(false);
        };
        QString Expected = H.Folder(1);
        if (kind == "document" || kind == "archive") {
            Expected = H.Folder(0);
            if (kind == "archive") {
                QVERIFY(QDir().mkpath(H.Path("packed")) && QDir().mkpath(H.Path("seed/sub")));
                QVERIFY(H.Put(H.Path("seed/sub/first.txt"), "synthetic"));
                QVERIFY(pack(H.Path("packed/into.7z"), H.Path("seed"), {"sub/first.txt"}));
                QVERIFY(H.Go(L, "packed"));
                QVERIFY(enterPanelFolder(L, "into.7z") && enterPanelFolder(L, "sub"));
                Expected = H.Path("packed/into.7z/sub");
            }
            QTRY_VERIFY(H.Focus(0, "first.txt"));
            QTRY_VERIFY(Bridge->Action("hc.tab.openDocument") && Bridge->Action("hc.tab.openDocument")->isEnabled());
            const int Before = R->TabCount();
            const bool Accepted = H.Run("hc.tab.openDocument");
            qInfo() << "openDocument accepted / tabs" << Accepted << Before << R->TabCount() << main_->statusBar()->currentMessage();
            QVERIFY(Accepted);
            using State = CDocumentPage::State;
            const bool Ready = QTest::qWaitFor([&] {
                const auto* Page = R->Document();
                return Page && Page->CurrentState() != State::Dormant && Page->CurrentState() != State::Opening;
            }, 20000);
            auto* Page = R->Document();
            if (Page) {
                auto* Doc = Page->Document();
                const auto Details = Doc->Details();
                const auto Rows = Details.documentState_["documents"].toArray();
                const auto Record = Rows.isEmpty() ? QJsonObject{} : Rows.first().toObject();
                const auto Current = Page->CurrentState();
                const auto Label = Current == State::ReadOnly ? "ReadOnly" : Current == State::Open ? "Open"
                    : Current == State::Opening ? "Opening" : Current == State::Failed ? "Failed" : "other";
                qInfo() << "document state / error" << Label << int(Current) << Doc->Error() << Record["error"].toString()
                        << Record["lifecycle"].toString() << Record["canSave"].toBool() << Doc->Running() << Page->Title();
                if (kind == "archive") H.Capture("command-archive");
                QVERIFY(Ready && Doc->Running());
                QCOMPARE(Record["lifecycle"].toString(), "ready");
                // 압축 파일에서 읽은 문서는 저장할 수 없어도 정상적으로 열린 상태다.
                QVERIFY(Current == State::Open || (kind == "archive" && Current == State::ReadOnly));
                QCOMPARE(Page->Title(), "first.txt");
            } else {
                H.Capture("command-no-page");
                qInfo() << "missing document" << L->TabCount() << R->TabCount() << main_->statusBar()->currentMessage();
                QFAIL("Document tab was not created");
            }
        } else if (kind == "registry") {
            QVERIFY(R->ShowRegistryView());
        } else if (kind == "environment") {
            QVERIFY(R->ShowEnvironmentView());
        } else {
            const auto Book = makeComic(H.Folder(0), "sample.cbz");
            QVERIFY(!Book.isEmpty() && Comics);
            QTRY_VERIFY_WITH_TIMEOUT(H.Focus(0, "sample.cbz"), 10000);
            Comics->Open(L, {Book}, hc::comic::OpenPlace::Opposite);
            QTRY_VERIFY(Comics->View() && R->ToolTab(Comics->View()) == R->CurrentTabIndex());
        }
        H.Set()->SetActive(R);
        QTRY_COMPARE(H.Set()->Active(), R);
        QTRY_VERIFY(!Prompt->accessibleName().isEmpty());
        const auto Shown = Prompt->accessibleName();
        auto File = H.Path("shell-folder.txt");
        Submit(QStringLiteral("cmd /D /U /C cd > \"%1\"").arg(QDir::toNativeSeparators(File)));
        if (kind == "archive") {
            QVERIFY(main_->statusBar()->currentMessage().contains("외부 명령"));
            QTest::qWait(400);
            QVERIFY(!QFile::exists(File));
            qInfo() << "archive prompt" << Shown << main_->statusBar()->currentMessage();
            QCOMPARE(QDir(Shown), QDir(Expected));
            return;
        }
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo(File).size() >= 4, 10000);
        QFile Output(File);
        QVERIFY(Output.open(QIODevice::ReadOnly));
        const auto Bytes = Output.readAll();
        const auto Actual = QString::fromUtf16(reinterpret_cast<const char16_t*>(Bytes.constData()), Bytes.size() / 2).trimmed();
        qInfo() << "command prompt / working directory" << Shown << Actual;
        QCOMPARE(QDir(Shown), QDir(Actual));
        QCOMPARE(QDir(Actual), QDir(Expected));
        if (kind == "document") {
            const auto Below = H.Folder(0) + "/below";
            const auto DocumentIndex = R->CurrentTabIndex();
            const auto Describe = [&](const char* Stage) {
                auto* Model = H.Model(1);
                qInfo() << Stage << "active R" << (H.Set()->Active() == R) << "tabs" << R->TabCount()
                        << "index" << R->CurrentTabIndex() << "document" << bool(R->Document())
                        << "path" << R->CurrentPath() << "loading" << (Model ? int(Model->IsLoading()) : -1)
                        << "left" << L->CurrentPath() << "prompt" << Prompt->accessibleName()
                        << "status" << main_->statusBar()->currentMessage();
            };
            const auto Diagnose = qScopeGuard([&] {
                if (QTest::currentTestFailed()) { Describe("cd failed"); H.Capture("command-cd-failure"); }
            });
            // 출력 파일은 콘솔이 닫히기 전에 생긴다. 창 재활성화 때의 포커스 복구까지 기다린다.
            QElapsedTimer Active;
            QVERIFY(QTest::qWaitFor([&] {
                if (GetForegroundWindow() != reinterpret_cast<HWND>(main_->winId()) || !main_->isActiveWindow())
                    Active.invalidate();
                else if (!Active.isValid()) Active.start();
                return Active.isValid() && Active.elapsed() >= 250;
            }, 10000));
            Describe("after cmd");
            QCOMPARE(H.Set()->Active(), R);
            QVERIFY(R->Document());
            QVERIFY(QDir().mkpath(Below));
            main_->ActivateCommandLine();
            QTRY_VERIFY(Line->lineEdit()->hasFocus());
            QCOMPARE(H.Set()->Active(), R);
            Submit("cd below");
            Describe("cd submitted");
            QTRY_VERIFY(!R->Document());
            QCOMPARE(R->CurrentTabIndex(), 0);
            QVERIFY(R->Document(DocumentIndex));
            QTRY_VERIFY(H.Model(1) && !H.Model(1)->IsLoading() && H.Model(1)->CanUseSnapshot());
            QTRY_COMPARE(QDir(R->CurrentPath()), QDir(Below));
            QTRY_COMPARE(QDir(Prompt->accessibleName()), QDir(Below));
            QCOMPARE(QDir(L->CurrentPath()), QDir(H.Folder(0)));
            Describe("cd done");
        }
    }

    void checkPanelKeysUi()
    {
        using namespace hc::ui::workspace;
        hc::tests::PanelHarness H(main_);
        QVERIFY(H.Prepare());
        auto* L = H.At(0);
        auto* R = H.At(1);
        QVERIFY(H.Room(R, hc::workspace::Edge::Bottom));
        auto* C = H.Split(R, hc::workspace::Edge::Bottom, "keys");
        // 왼쪽의 마지막 탭을 보내면 패널이 둘로 줄어 기본 메뉴로 돌아간다. 세 패널 메뉴까지 검사한다.
        QVERIFY(C && L->InsertTab(L->CaptureWorkspace(0).tabs_.first(), -1, false) >= 0);
        QVERIFY(H.Focus(0, "first.txt"));
        const auto Id = L->TabIds().first();
        auto* Tabs = main_->Tabs();
        QVERIFY(Tabs->CanInvoke("hc.tab.sendTo"));
        bool Seen = false;
        QTimer Pick;
        connect(&Pick, &QTimer::timeout, &Pick, [&] {
            auto* Dialog = qobject_cast<CTabSendDialog*>(QApplication::activeModalWidget());
            if (!Dialog) return;
            Pick.stop();
            Seen = true;
            Dialog->Select(Tabs->Commands()->Workspace(), R->Id());
            QTest::keyClick(Dialog, Qt::Key_Return);
        });
        Pick.start(60);
        H.Key(Qt::Key_Slash, Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier);
        QTRY_VERIFY(Seen);
        QTRY_VERIFY(R->FindTab(Id) >= 0);
        QVERIFY(L->FindTab(Id) < 0);
        QCOMPARE(H.Set()->Count(), 3);
        Tabs->OpenTabMenu(R, R->FindTab(Id), R->mapToGlobal(QPoint(20, 40)), false);
        QPointer<QMenu> Menu = main_->findChild<QMenu*>("hc.tabMenu");
        QVERIFY(Menu);
        auto* Send = Menu->findChild<CTabSendMenu*>();
        QVERIFY(Send);
        QAction* Into = nullptr;
        for (auto* Action : Send->actions()) if (Action->text() == H.Set()->DisplayName(C)) Into = Action;
        QVERIFY(Into && Into->isEnabled());
        Into->trigger();
        if (Menu) Menu->close();
        QTRY_VERIFY(C->FindTab(Id) >= 0);
        QCOMPARE(R->FindTab(Id), -1);
    }
