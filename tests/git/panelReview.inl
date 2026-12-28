// 검토 항목마다 저장소와 대상 경로를 분리해 앞 시험의 선택이나 작업이 다음 결과를 가리지 않게 한다.
void exerciseGitReview(int Number)
{
    using namespace hc::git;
    namespace G = hc::git::ui;
    QVERIFY(localOnly_);
    QTemporaryDir Root;
    QVERIFY(Root.isValid());
    const auto Source = Root.filePath("PhotoNote"), Out = Root.filePath("out");
    QVERIFY(QDir().mkpath(Source) && QDir().mkpath(Out));
    const auto Path = [&](const QString& File) { return QDir(Source).filePath(File); };
    const auto Target = [&](const QString& File) { return QDir(Out).filePath(File); };
    const auto Bytes = [](const QString& Name) { QFile File(Name); return File.open(QIODevice::ReadOnly) ? File.readAll() : QByteArray{}; };
    const auto Git = [&](QStringList Args) { return hc::test::RunGit(Source, Args); };
    Git({"init", "-q"});
    hc::test::WriteFile(Path("view.cpp"), "parent\n");
    hc::test::WriteFile(Path("src/a/one.txt"), "one\n");
    hc::test::WriteFile(Path("src/b/one.txt"), "two\n");
    hc::test::WriteFile(Path(".gitattributes"), "*.txt text eol=crlf\n");
    const auto First = hc::test::Commit(Source, "parent", 1);
    hc::test::WriteFile(Path("view.cpp"), Number == 27 ? QByteArray("commit\n").repeated(180) : QByteArray("commit\n"));
    if (Number == 10 || Number == 30) Git({"archive", "--format=zip", "-o", "files.zip", "HEAD", "view.cpp"});
    if (Number == 33) hc::test::WriteFile(Path("added.cpp"), "added\n");
    if (Number == 36) hc::test::WriteFile(Path("src/a/aaa.txt"), "late\n");
    const auto Second = hc::test::Commit(Source, "commit", 2);
    hc::test::WriteFile(Path("view.cpp"), "work\n");
    if (Number == 2 || Number == 38 || Number == 39 || Number == 40) {
        hc::test::WriteFile(Path("src/a/one.txt"), "updated a\n");
        hc::test::WriteFile(Path("src/b/one.txt"), "updated b\n");
    }
    const auto Bare = Root.filePath("bare.git");
    if (Number == 20) Git({"clone", "--bare", "--local", "--no-hardlinks", Source, Bare});
    auto Opened = Repository::Open(Number == 20 ? Bare : Source, hc::defaults::Git(), {});
    QVERIFY(Opened.HasValue());
    const auto Id = Opened.Value()->Info().id_;
    auto& Registry = RepositoryRegistry::Shared();
    Registry.NoteOpened(Id, {Second, "main", "refs/heads/main", QDateTime::currentDateTimeUtc()});
    Registry.NoteOpened(Id, {First, "v1.0", {}, QDateTime::currentDateTimeUtc()});
    QTRY_VERIFY_WITH_TIMEOUT(Registry.Opened(Id, Second) && Registry.Opened(Id, First), 5000);
    const auto AddressFor = [&](const QByteArray& Commit, const QByteArray& Folder = {}) { return Address({Id, Commit, Folder, true}); };
    auto* Panel = panels_.front();
    auto* Peer = panels_.back();
    auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
    const auto Go = [&](CmpPanel* Side, const QString& To) {
        Side->ChangeCurrentPath(To, {});
        return QTest::qWaitFor([&] {
            auto* M = qobject_cast<CFSModel*>(model(Side));
            return M && !M->IsLoading() && !M->HasPlaceholder() && M->CanUseSnapshot() &&
                (IsGit(To) ? Side->CurrentPath() == To && M->property("hc.git.values").toHash().contains("done") :
                QDir::cleanPath(QDir::fromNativeSeparators(Side->CurrentPath())) == QDir::cleanPath(QDir::fromNativeSeparators(To)));
        }, 15000);
    };
    auto& Store = hc::settings::AppSettings();
    const auto General = Store.Read(hc::settings::Section::General).toObject();
    const auto ColumnsBefore = Store.Read(hc::settings::Section::Columns);
    const auto KeysBefore = Store.Read(hc::settings::Section::Shortcuts);
    const auto Apply = [&](const QString& Key, const QString& Value) {
        auto Next = Store.Read(hc::settings::Section::General).toObject();
        auto Options = Next.value("git").toObject(hc::defaults::Git());
        Options[Key] = Value;
        Next["git"] = Options;
        Store.Put(hc::settings::Section::General, Next);
        Panel->Git()->ReloadSettings();
    };
    const auto Cleanup = qScopeGuard([&] {
        Panel->Git()->compareForTest_ = {};
        Peer->Git()->compareForTest_ = {};
        Bridge->CancelClipboard();
        for (auto* Window : main_->findChildren<QDialog*>("hc.git.copyResult")) Window->close();
        Store.Put(hc::settings::Section::General, General);
        main_->Solo()->ShowBoth();
        for (auto* Side : {Panel, Peer}) {
            if (auto* View = Side->GetFocusView(Side->CurrentTabIndex()); View && View->objectName() == "hc.git.preview")
                Side->CloseQuickView(Side->CurrentTabIndex());
            while (Side->TabCount() > 1) {
                int Before = Side->TabCount();
                Side->CloseTab();
                if (Before == Side->TabCount()) break;
            }
            Go(Side, unc_);
        }
        QTest::qWait(80);
        Store.Put(hc::settings::Section::Columns, ColumnsBefore);
        Store.Put(hc::settings::Section::Shortcuts, KeysBefore);
        emit TyStCommandMgr::GetInstance()->ShortcutsChanged();
    });
    const auto Activate = [&] {
        QEvent Event(QEvent::WindowActivate);
        QApplication::sendEvent(main_, &Event);
    };
    const auto RefreshKey = [&](Qt::KeyboardModifiers Modifiers = {}) {
        Panel->SetFocusView(Panel->CurrentTabIndex());
        emit Panel->sig_NotifyPanelActivated();
        QTest::keyClick(QApplication::focusWidget() ? QApplication::focusWidget() : Panel, Qt::Key_F5, Modifiers);
    };
    QVERIFY(Go(Peer, Out));
    if (Number == 12 || Number == 16 || Number == 31 || Number == 32) {
        if (Number == 16) Apply("networkDrives", "auto");
        if (Number == 32) model(Panel)->setProperty("hc.git.testNetwork", true);
        const auto Clear = qScopeGuard([&] { model(Panel)->setProperty("hc.git.testNetwork", {}); });
        QVERIFY(Go(Panel, Source));
        auto* Chip = Panel->findChild<QPushButton*>("hc.git.branch");
        if (Number == 32) {
            QTRY_VERIFY_WITH_TIMEOUT(Chip && Chip->isVisible() && Chip->property("read").toBool(), 5000);
            Chip->click();
        }
        QTRY_VERIFY_WITH_TIMEOUT(Chip && Chip->isVisible() && Chip->text() == "main", 10000);
        Git({"branch", "-m", "review"});
        if (Number == 12) RefreshKey();
        else if (Number == 31) RefreshKey(Qt::ControlModifier);
        else Activate();
        QTRY_COMPARE_WITH_TIMEOUT(Chip->text(), QString("review"), 4500);
        if (Number == 32) {
            QVERIFY(Go(Panel, Path("src")));
            Git({"branch", "-m", "child"});
            Activate();
            QTRY_COMPARE_WITH_TIMEOUT(Chip->text(), QString("child"), 4500);
            QVERIFY(Go(Panel, Out));
            QTRY_VERIFY_WITH_TIMEOUT(Chip->property("read").toBool(), 3000);
            QVERIFY(Go(Panel, Source));
            QTest::qWait(450);
            QVERIFY(Chip->property("read").toBool());
        } else if (Number == 12 || Number == 31) {
            QMenu Menu;
            Panel->Git()->ContextMenu(&Menu, {});
            auto* Web = Menu.findChild<QAction*>("hc.git.webPage");
            QVERIFY(Web && Web->icon().isNull());
            Git({"branch", "-m", "toolbar"});
            auto* Action = Bridge->Action(Number == 12 ? "hc.navigate.refresh" : "hc.navigate.forceRefresh");
            QVERIFY(Action && Action->isEnabled());
            Action->trigger();
            QTRY_COMPARE_WITH_TIMEOUT(Chip->text(), QString("toolbar"), 4500);
        }
        return;
    }
    if (Number == 17) {
        Panel->AddTab();
        Panel->ChangeCurrentPath(AddressFor(Second), {});
        QVERIFY(Panel->MoveCurrentTabTo(Peer));
        QTRY_VERIFY_WITH_TIMEOUT(Peer->CurrentPath() == AddressFor(Second) && model(Peer)->property("hc.git.values").toHash().contains("done"), 5000);
        QVERIFY(Peer->findChild<QWidget*>("hc.git.band")->isVisible());
        return;
    }
    if (Number == 24) {
        // 시스템의 실제 소유권은 바꾸지 않는다. 다른 사용자 소유로 판별한 뒤의 경로만 시험한다.
        QVERIFY(Registry.Trust(Source));
        auto* Current = model(Panel);
        Current->setProperty("hc.git.testTrustRoot", Source);
        const auto Reset = qScopeGuard([&] {
            Current->setProperty("hc.git.testTrustRoot", {});
            (void)Registry.Distrust(Source);
        });
        QVERIFY(Go(Panel, AddressFor(Second)));
        QVERIFY(Registry.Distrust(Source));
        auto* Summary = Panel->findChild<QLabel*>("hc.git.summary");
        QTRY_VERIFY_WITH_TIMEOUT(Summary && Summary->text().contains(tr("신뢰할지")) && Current->rowCount() == 0, 6000);
        QVERIFY(Registry.Trust(Source));
        QTRY_VERIFY_WITH_TIMEOUT(Current->rowCount() > 0 && Panel->CurrentPath() == AddressFor(Second) &&
            !Summary->text().contains(tr("신뢰할지")), 7000);
        return;
    }
    QVERIFY(Go(Panel, AddressFor(Second)));
    auto* Grid = qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex()));
    auto* Model = qobject_cast<CFSModel*>(model(Panel));
    QVERIFY(Bridge && Grid && Model);
    const auto Find = [&](const QString& Name) {
        for (int I = 0; I < Model->rowCount(); ++I) {
            const auto At = Model->index(I, 0);
            const auto Item = Model->GetFileInfo(At);
            if (Item && Item->Name_ == Name) return At;
        }
        return QModelIndex{};
    };
    const auto Focus = [&](CmpPanel* Side) { Side->SetFocusView(Side->CurrentTabIndex()); emit Side->sig_NotifyPanelActivated(); };
    const auto Cursor = [&](const QString& Name) {
        const auto File = Model->GetFileInfo(Find(Name));
        if (File && File->storageEntry_) Grid->RestoreSelection({}, hc::workspace::SelectionKey(*File->storageEntry_));
        return Grid->ViewIndex(Find(Name));
    };
    Focus(Panel);
    if (Number == 25 || Number == 26) {
        const bool Single = Number == 26;
        QVERIFY(Panel->Git()->Execute(Single ? "hc.git.fileHistory" : "hc.git.history", Cursor("view.cpp")));
        G::Page* Page = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((Page = GitPanel::Page(Peer->GetFocusView(Peer->CurrentTabIndex()))) && Page->CurrentDiff(), 10000);
        Focus(Peer);
        auto* List = Page->findChild<QWidget*>(Single ? "hc.git.fileHistory.versions" : "hc.git.history.commits");
        QVERIFY(List);
        QObject::disconnect(Page, &G::Page::sigOpenCommit, nullptr, nullptr);
        QObject::disconnect(Page, &G::Page::sigPreview, nullptr, nullptr);
        QSignalSpy Preview(Page, &G::Page::sigPreview);
        List->setFocus();
        QTest::keyClick(List, Qt::Key_Return);
        if (Single) {
            auto* Diff = Page->findChild<G::DiffView*>();
            QVERIFY(Diff && (Diff->hasFocus() || Diff->isAncestorOf(QApplication::focusWidget())));
            return;
        }
        auto* Files = Page->findChild<QWidget*>("hc.git.history.files");
        auto* Button = Page->findChild<QPushButton*>("hc.git.history.open");
        auto* Input = Page->findChild<QWidget*>("hc.git.history.find");
        QVERIFY(Files && Button && Input);
        const bool Moved = Files->hasFocus();
        QTest::keyClick(Files, Qt::Key_Return);
        Button->setFocus();
        QSignalSpy Presses(Button, &QPushButton::clicked);
        QTest::keyClick(Button, Qt::Key_Space);
        QTest::keyClick(Button, Qt::Key_Return);
        QTest::qWait(160);
        auto* Editor = qobject_cast<QLineEdit*>(Input);
        QVERIFY(Editor);
        TyStCommandMgr::GetInstance()->SetShortcutWithCMD(Qt::Key_X, "hc.git.openCommit");
        Editor->setFocus();
        QTest::keyClicks(Editor, "x");
        qInfo() << "history" << Moved << Preview.size() << Presses.size() << Editor->text();
        QVERIFY(Moved);
        QCOMPARE(Preview.size(), 1);
        QCOMPARE(Presses.size(), 2);
        QCOMPARE(Editor->text(), QString("x"));
        return;
    }
    if (Number == 27) {
        QVERIFY(Bridge->ExecuteCommand("hc.viewer.quick", Cursor("view.cpp")));
        QAbstractScrollArea* Text = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((Text = Peer->findChild<QAbstractScrollArea*>("hc.git.diff.text")) &&
            Text->isVisible() && Text->verticalScrollBar()->maximum() > 0, 8000);
        Focus(Peer);
        Text->setFocus();
        Text->verticalScrollBar()->setValue(0);
        QApplication::clipboard()->clear();
        QTest::keyClick(Text, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClick(Text, Qt::Key_C, Qt::ControlModifier);
        QTest::keyClick(Text, Qt::Key_Space);
        bool Dialog = false;
        QTimer Dismiss;
        connect(&Dismiss, &QTimer::timeout, main_, [&] {
            if (auto* Window = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
                Dialog = true;
                Window->reject();
            }
        });
        Dismiss.start(20);
        QTest::keyClick(Text, Qt::Key_Delete);
        QTest::keyClick(Text, Qt::Key_F2);
        QTest::qWait(120);
        QVERIFY(!Dialog && Text->hasFocus());
        QVERIFY(!QApplication::clipboard()->text().isEmpty());
        QVERIFY(Text->verticalScrollBar()->value() > 0);
        return;
    }
    if (Number == 46) {
        // 밖에서 고친 파일은 창을 다시 활성화하지 않아도 F5만으로 비교 값에 나타난다.
        const auto Key = Address({Id, Second, "view.cpp", false});
        const auto Different = [&] { return Model->property("hc.git.values").toHash().value(Key).toHash().contains("1"); };
        QTRY_VERIFY_WITH_TIMEOUT(Different(), 5000);
        hc::test::WriteFile(Path("view.cpp"), "commit\n");
        RefreshKey();
        QTRY_VERIFY_WITH_TIMEOUT(!Different(), 6000);
        hc::test::WriteFile(Path("view.cpp"), "again\n");
        RefreshKey(Qt::ControlModifier);
        QTRY_VERIFY_WITH_TIMEOUT(Different(), 6000);
        QVERIFY(Panel->Git()->Execute("hc.git.changedOnly"));
        QTRY_VERIFY_WITH_TIMEOUT(Model->GetRoot()->property("hc.git.changed").toBool() && !Model->IsLoading() && Model->rowCount() > 0, 8000);
        const auto Before = Model->rowCount();
        QTest::qWait(300);
        Cursor("view.cpp");
        const auto Focused = Grid->CaptureFocus();
        QVERIFY(!Focused.isEmpty());
        hc::test::WriteFile(Path("src/a/one.txt"), "changed outside\n");
        RefreshKey();
        QTRY_COMPARE_WITH_TIMEOUT(Model->rowCount(), Before + 1, 8000);
        QTRY_COMPARE_WITH_TIMEOUT(Grid->CaptureFocus(), Focused, 3000);
        return;
    }
    if (Number == 47) {
        // 내려받지 않도록 정한 경우에도 복사가 시작되지 않은 까닭을 알린다.
        Apply("extractContent", "filtered");
        Apply("acquire", "never");
        const auto Reset = qScopeGuard([&] { Panel->Git()->offerForTest_ = {}; });
        bool Called = false;
        Panel->Git()->offerForTest_ = [&] { Called = true; return GitPanel::CopyResult::Ready; };
        auto Copy = Bridge->Dispatch("hc.file.copy", {{"destination", Out}, {"conflict", "replace"}}, "test", Cursor("view.cpp"));
        QTRY_VERIFY_WITH_TIMEOUT(Copy.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready, 6000);
        const auto Result = Copy.get();
        QVERIFY(!Called && !Result.HasValue() && !QFileInfo::exists(Target("view.cpp")));
        QCOMPARE(Result.Failure().code_, std::string("git-lfs-disabled"));
        QVERIFY(hc::ui::ErrorText(Result.Failure()).contains("Git LFS"));
        return;
    }
    if (Number == 28 || Number == 42) {
        // 내려받기는 시험으로 대체한다. 파일 확인, 대화 상자가 닫힐 때의 창 활성화와 복사는 실제 경로를 따른다.
        Apply("extractContent", "filtered");
        const auto Reset = qScopeGuard([&] { Panel->Git()->offerForTest_ = {}; });
        const auto Copy = [&] {
            return Bridge->Dispatch("hc.file.copy", {{"destination", Out}, {"conflict", "replace"}}, "test", Cursor("view.cpp"));
        };
        bool Called = false;
        Panel->Git()->offerForTest_ = [&] {
            Called = true;
            Activate();
            QTest::qWait(400);
            return Number == 28 ? GitPanel::CopyResult::Ready : GitPanel::CopyResult::Cancelled;
        };
        auto FirstCopy = Copy();
        QTRY_VERIFY_WITH_TIMEOUT(FirstCopy.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready, 6000);
        const auto Result = FirstCopy.get();
        QVERIFY(Called);
        QVERIFY2(Result.HasValue(), Result.HasValue() ? "" : Result.Failure().code_.c_str());
        if (Number == 28) {
            QTRY_COMPARE_WITH_TIMEOUT(Bytes(Target("view.cpp")), QByteArray("commit\n"), 6000);
            return;
        }
        QVERIFY(Result.Value().jobId_.empty() && !QFileInfo::exists(Target("view.cpp")));
        Panel->Git()->offerForTest_ = [&] { Cursor("src"); return GitPanel::CopyResult::Ready; };
        auto Moved = Copy();
        QTRY_VERIFY_WITH_TIMEOUT(Moved.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready, 6000);
        const auto Cancelled = Moved.get();
        QVERIFY(Cancelled.HasValue() && Cancelled.Value().jobId_.empty());
        Panel->Git()->offerForTest_ = [] { return GitPanel::CopyResult::Failed; };
        auto Failure = Copy();
        QTRY_VERIFY_WITH_TIMEOUT(Failure.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready, 6000);
        const auto Failed = Failure.get();
        QVERIFY(!Failed.HasValue() && Failed.Failure().category_ == hc::storage::ErrorCategory::Unavailable);
        return;
    }
    if (Number == 29) {
        QVERIFY(Bridge->ExecuteCommand("hc.viewer.quick", Cursor("view.cpp")));
        QTRY_VERIFY_WITH_TIMEOUT(Peer->findChild<G::DiffView*>(), 6000);
        QTest::qWait(300);
        const auto Focused = Grid->CaptureFocus();
        const auto Scroll = Grid->CaptureScrollState();
        QSignalSpy Changed(Grid, &CGridView::sigPreviewSelectionChanged);
        Activate();
        Panel->Git()->Refresh(GitPanel::RefreshReason::FileJob);
        QTest::qWait(650);
        const auto Signals = Changed.size();
        const bool Kept = Grid->CaptureFocus() == Focused && Grid->CaptureScrollState() == Scroll;
        Panel->Git()->Execute("hc.viewer.close");
        QVERIFY(Panel->Git()->Execute("hc.git.changedOnly"));
        QTRY_VERIFY_WITH_TIMEOUT(!Model->IsLoading() && !Find("src").isValid() && Find("view.cpp").isValid(), 6000);
        Cursor("view.cpp");
        const auto ChangedFocus = Grid->CaptureFocus();
        const auto Revision = Model->DirectoryGeneration();
        Activate();
        QTest::qWait(600);
        const auto After = Model->DirectoryGeneration();
        qInfo() << "activation" << Signals << Kept << Revision << After;
        QCOMPARE(Signals, 0);
        QVERIFY(Kept);
        QCOMPARE(After, Revision);
        hc::test::WriteFile(Path("src/a/one.txt"), "edited\n");
        Panel->Git()->Refresh(GitPanel::RefreshReason::FileJob);
        QTRY_VERIFY_WITH_TIMEOUT(!Model->IsLoading() && Find("one.txt").isValid(), 8000);
        QCOMPARE(Grid->CaptureFocus(), ChangedFocus);
        return;
    }
    if (Number == 33) {
        QVERIFY(Panel->Git()->Execute("hc.git.commitFiles"));
        QTRY_VERIFY_WITH_TIMEOUT(!Model->IsLoading() && !Find("src").isValid() && Find("added.cpp").isValid(), 8000);
        QVERIFY(Panel->Git()->Execute("hc.git.fileHistory", Cursor("added.cpp")));
        G::Page* Page = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((Page = GitPanel::Page(Peer->GetFocusView(Peer->CurrentTabIndex()))) && Page->CurrentDiff(), 6000);
        QCOMPARE(Page->CaptureState()["from"].toString(), QString::fromLatin1(Second));
        QCOMPARE(Page->CurrentDiff()->new_.path_, QByteArray("added.cpp"));
        return;
    }
    if (Number == 34) {
        QVERIFY(Panel->Git()->Execute("hc.git.changedOnly"));
        auto Profile = Grid->ColumnProfile();
        Profile.sorts_ = {{Profile.primaryNameId_, Qt::DescendingOrder}};
        for (auto& Width : Profile.columns_.front().widths_) Width.value_ = 42;
        QVERIFY(Grid->ApplyColumnProfile(Profile, CGridView::ApplyReason::Sync));
        const auto Width = Grid->ColumnProfile().columns_.front().widths_.front().value_;
        QTRY_VERIFY_WITH_TIMEOUT(!Model->IsLoading() && !Find("src").isValid() && Find("view.cpp").isValid(), 8000);
        QCOMPARE(Grid->ColumnProfile().sorts_, Profile.sorts_);
        QCOMPARE(Grid->ColumnProfile().columns_.front().widths_.front().value_, Width);
        return;
    }
    if (Number == 35) {
        QVERIFY(Go(Peer, AddressFor(First)));
        auto* Link = Panel->findChild<QPushButton*>("hc.git.link");
        QTRY_VERIFY_WITH_TIMEOUT(Link && Link->isChecked(), 4000);
        QVERIFY(Peer->Git()->Execute("hc.git.changedOnly"));
        QTRY_VERIFY_WITH_TIMEOUT(model(Peer)->GetRoot()->property("hc.git.changed").toBool() && !model(Peer)->IsLoading(), 6000);
        // 상대가 첫 목표를 여는 순간 다음 위치를 전달한다.
        Model->ChangeDirectory("src");
        QTRY_COMPARE_WITH_TIMEOUT(Panel->CurrentPath(), AddressFor(Second, "src"), 3000);
        Model->ChangeDirectory("a");
        QTRY_COMPARE_WITH_TIMEOUT(Panel->CurrentPath(), AddressFor(Second, "src/a"), 4000);
        QTRY_COMPARE_WITH_TIMEOUT(Peer->CurrentPath(), AddressFor(First, "src/a"), 6000);
        QVERIFY(Link->isChecked());
        return;
    }
    if (Number == 36) {
        auto Profile = Grid->ColumnProfile();
        Profile.sorts_ = {{Profile.columns_.back().id_, Qt::AscendingOrder}};
        QVERIFY(Grid->ApplyColumnProfile(Profile, CGridView::ApplyReason::Sync));
        QVERIFY(Go(Panel, AddressFor(Second, "src/a")));
        const auto Date = [&](const QString& Name) {
            const auto File = Model->GetFileInfo(Find(Name));
            return File && File->storageEntry_ ? Model->property("hc.git.values").toHash()
                .value(QString::fromStdString(File->storageEntry_->locator_.root_)).toHash().value("2").toDateTime() : QDateTime{};
        };
        Cursor("aaa.txt");
        const auto Focused = Grid->CaptureFocus();
        QTRY_VERIFY_WITH_TIMEOUT(Date("one.txt").isValid() && Date("one.txt") < Date("aaa.txt") && !Model->SortRanksPending(), 6000);
        const auto Rank = [&](const QString& Name) { return Model->index(Find(Name).row(), 3).data(CFSModel::GridSortRole).toInt(); };
        QTRY_VERIFY_WITH_TIMEOUT(Rank("one.txt") < Rank("aaa.txt"), 3000);
        QCOMPARE(Grid->CaptureFocus(), Focused);
        return;
    }
    if ((Number >= 37 && Number <= 40) || Number == 44) {
        using User = hc::remote::test::PanelUser;
        const bool Mixed = Number == 37 || Number == 44;
        const bool Remote = Number == 40 || Number == 44;
        Apply("extractContent", "filtered");
        Apply("extractDate", "commit");
        QStringList Selected;
        if (Mixed) {
            const auto Blob = Git({"rev-parse", "HEAD:src/a/one.txt"}).trimmed();
            const auto Files = hc::test::RunGit(Source, {"mktree"}, "100644 blob " + Blob + "\taux.md\n160000 commit " +
                First + "\tmodule\n100644 blob " + Blob + "\tvalid.txt\n").trimmed();
            const auto Tree = hc::test::RunGit(Source, {"mktree"}, "040000 tree " + Files + "\titems\n").trimmed();
            const auto Commit = Git({"commit-tree", QString::fromLatin1(Tree), "-m", "mixed"}).trimmed();
            QVERIFY(Go(Panel, AddressFor(Commit)));
            Cursor("items");
        } else {
            QVERIFY(Panel->Git()->Execute("hc.git.changedOnly"));
            QTRY_VERIFY_WITH_TIMEOUT(!Model->IsLoading() && Find("one.txt").isValid(), 8000);
            for (int I = 0; I < Model->rowCount(); ++I) {
                const auto File = Model->GetFileInfo(Model->index(I, 0));
                if (File && File->Name_ == "one.txt" && File->storageEntry_)
                    Selected << hc::workspace::SelectionKey(*File->storageEntry_);
            }
            QCOMPARE(Selected.size(), 2);
            Grid->RestoreSelection(Selected, Selected.front());
        }
        hc::remote::test::PeerDisk Disk;
        hc::remote::test::PeerPc Shop;
        const auto Pc = hc::remote::profiles::NewId();
        const auto Prior = Store.Object();
        const auto Close = qScopeGuard([&] {
            if (!Remote) return;
            Go(Peer, Out);
            auto& Sessions = hc::remote::panel::Sessions::Shared();
            if (auto Client = std::exchange(Sessions.client_, {})) Client->Stop();
            Sessions.links_.clear();
            Sessions.recent_.clear();
            Store.Replace(Prior);
            Store.Commit();
            hc::remote::peer::ForgetComputer(hc::settings::Paths().directory_, Pc);
        });
        const auto Archive = Remote ? Disk.At("D/대상/out.7z") : Target("out.7z");
        if (Number == 38) {
            QTimer Submit;
            int Tries = 0;
            connect(&Submit, &QTimer::timeout, main_, [&] {
                auto* Dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if (!Dialog) return;
                if (Dialog->objectName() != "hc.archive.create" || ++Tries > 80) { Dialog->reject(); return; }
                if (Tries == 1) {
                    Dialog->findChild<QComboBox*>("hc.archive.create.format")->setCurrentIndex(0);
                    Dialog->findChild<QLineEdit*>("hc.archive.create.path")->setText(Out);
                    Dialog->findChild<QLineEdit*>("hc.archive.create.filename")->setText("out.7z");
                    Dialog->findChild<QCheckBox*>("hc.archive.create.encrypt")->setChecked(false);
                } else if (auto* Queue = Dialog->findChild<QPushButton*>("hc.archive.create.queue"); Queue && Queue->isEnabled())
                    Queue->click();
            });
            Submit.start(60);
            Focus(Panel);
            auto* Create = Bridge->Action("hc.archive.create");
            QVERIFY(Create && Create->isEnabled());
            Create->trigger();
            QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(Archive), 12000);
        } else {
            Focus(Panel);
            auto Copy = Bridge->Dispatch("hc.clipboard.copy", {}, "test", Grid->CursorIndexForMenu());
            QTRY_VERIFY_WITH_TIMEOUT(Copy.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready, 6000);
            QVERIFY(Copy.get().HasValue());
            if (Remote) QVERIFY(Disk.Folder("D/대상"));
            QVERIFY(pack(Archive, Source, {"view.cpp"}));
            if (Remote) QVERIFY(Shop.Start(Disk.Config(Pc, tr("작업실 PC"))));
            hc::remote::test::PanelUser Me(main_, Bridge);
            if (Remote) QVERIFY(User::Go(Peer, tr("작업실 PC D:\\대상")));
            else {
                Focus(Peer);
                QVERIFY(Bridge->ExecuteCommand("hc.navigate.refresh"));
                QTRY_VERIFY_WITH_TIMEOUT(User::Names(Peer).contains("out.7z"), 6000);
            }
            QVERIFY(User::Enter(Peer, "out.7z"));
            Focus(Peer);
            auto Paste = Bridge->Dispatch("hc.clipboard.paste", {}, "test", {});
            QTRY_VERIFY_WITH_TIMEOUT(Paste.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready, 6000);
            const auto Answer = Paste.get();
            QVERIFY2(Answer.HasValue(), Answer.HasValue() ? "" : Answer.Failure().code_.c_str());
            const auto State = Me.Ended(Answer.Value().jobId_, 20000);
            QVERIFY2(State.state_ == hc::operations::JobState::Completed, State.error_ ? State.error_->code_.c_str() : hc::operations::StateName(State.state_));
            QCOMPARE(State.skippedItems_, Mixed ? 2u : 0u);
            QCOMPARE(State.external_, Remote);
        }
        const auto Members = packed(Archive);
        if (Mixed) {
            QCOMPARE(Members.value("items/valid.txt"), QByteArray("one\n"));
            QVERIFY(!Members.contains("items/aux.md") && !Members.contains("items/module"));
            QTRY_VERIFY_WITH_TIMEOUT(main_->findChild<QTableWidget*>("hc.git.skipped"), 4000);
        } else {
            QCOMPARE(Members.value("src/a/one.txt"), QByteArray("one\r\n"));
            QCOMPARE(Members.value("src/b/one.txt"), QByteArray("two\r\n"));
            QVERIFY(!Members.contains("one.txt"));
            const hc::storage::Locator Top{hc::storage::LocatorKind::Archive, QDir::toNativeSeparators(Archive).toStdString(), {{"wcx", "/"}}};
            auto Reader = hc::storage::MakeWcxReadProvider({}, Top, {}, hc::plugins::MakeApprovedWcxBackend(hc::plugins::BuiltinSevenZipOptions()));
            auto Entry = Top;
            Entry.nesting_.back().entry_ = "/src/a/one.txt";
            const auto File = Reader->Resolve(Entry, {}).get();
            QVERIFY(File.HasValue());
            QCOMPARE(File.Value().modifiedUtcMs_ / 1000, Git({"show", "-s", "--format=%ct", "HEAD"}).trimmed().toLongLong());
        }
        return;
    }
    if (Number == 41) {
        auto Copy = Bridge->Dispatch("hc.clipboard.copy", {}, "test", Cursor("view.cpp"));
        QTRY_VERIFY_WITH_TIMEOUT(Copy.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready, 5000);
        QVERIFY(Copy.get().HasValue());
        QVERIFY(QTest::qWaitFor([&] { return QDir().rename(Source, Root.filePath("gone")); }, 5000));
        Focus(Peer);
        auto Paste = Bridge->Dispatch("hc.clipboard.paste", {}, "test", {});
        QTRY_VERIFY_WITH_TIMEOUT(Paste.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready, 6000);
        const auto Result = Paste.get();
        QVERIFY(!Result.HasValue());
        QCOMPARE(Result.Failure().category_, hc::storage::ErrorCategory::Unavailable);
        QVERIFY(hc::ui::DescribeError("git-copy-source-unavailable").Summary().contains(tr("저장소")));
        QVERIFY(hc::ui::DescribeError("git-read-only").Summary().contains(tr("읽기 전용")));
        return;
    }
    if (Number == 45) {
        Apply("extractContent", "filtered");
        Panel->AddTab();
        QVERIFY(Go(Panel, AddressFor(Second)));
        Focus(Panel);
        const auto Restore = qScopeGuard([&] { Panel->Git()->offerForTest_ = {}; });
        const QPointer<CFSModel> Closing = qobject_cast<CFSModel*>(model(Panel));
        auto* Active = qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex()));
        QVERIFY(Closing && Active);
        QModelIndex File;
        for (int Row = 0; Row < Closing->rowCount(); ++Row) {
            const auto At = Closing->index(Row, 0);
            const auto Item = Closing->GetFileInfo(At);
            if (Item && Item->Name_ == "view.cpp") File = Active->ViewIndex(At);
        }
        QVERIFY(File.isValid());
        bool Asked = false;
        Panel->Git()->offerForTest_ = [&] {
            Asked = true;
            Panel->CloseTab();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            return GitPanel::CopyResult::Ready;
        };
        auto Copy = Bridge->Dispatch("hc.file.copy", {{"destination", Out}}, "test", File);
        QTRY_VERIFY_WITH_TIMEOUT(Copy.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready, 6000);
        const auto Result = Copy.get();
        QVERIFY(Asked && (Closing.isNull() || Closing != model(Panel)));
        QVERIFY(Result.HasValue() && Result.Value().jobId_.empty());
        QVERIFY(!QFileInfo::exists(Target("view.cpp")));
        return;
    }
    if (Number == 43) {
        auto* Manager = TyStCommandMgr::GetInstance();
        Manager->DelShortcut(Qt::Key_F3, "hc.viewer.open");
        Manager->SetShortcutWithCMD(Qt::CTRL | Qt::ALT | Qt::Key_J, "hc.viewer.open");
        QMenu Menu;
        QVERIFY(Panel->Git()->ContextMenu(&Menu, Cursor("view.cpp")));
        auto* View = Menu.findChild<QAction*>("hc.viewer.open");
        QVERIFY(View && View->text().endsWith("Ctrl+Alt+J"));
        Manager->DelShortcut(Qt::CTRL | Qt::Key_G, "hc.navigate.favorites");
        Manager->SetShortcutWithCMD(Qt::CTRL | Qt::ALT | Qt::Key_K, "hc.navigate.favorites");
        QVERIFY(Panel->Git()->Execute("hc.git.menu"));
        auto* More = Panel->findChild<QMenu*>("hc.git.moreMenu");
        QVERIFY(More);
        const auto Actions = More->actions();
        More->close();
        QVERIFY(std::any_of(Actions.cbegin(), Actions.cend(), [&](QAction* Entry) {
            return Entry->text().contains(tr("즐겨찾기에 추가")) && Entry->text().endsWith("Ctrl+Alt+K");
        }));
        Panel->Git()->ReadFailed(Model);
        auto* Summary = Panel->findChild<QLabel*>("hc.git.summary");
        QVERIFY(Summary && Summary->text().contains(tr("지금")));
        return;
    }
    if (Number == 2) {
        QVERIFY(Panel->Git()->Execute("hc.git.changedOnly"));
        QTRY_VERIFY_WITH_TIMEOUT(!Model->IsLoading() && Find("one.txt").isValid(), 12000);
        QStringList Keys;
        QModelIndex Index;
        for (int Row = 0; Row < Model->rowCount(); ++Row) {
            const auto Item = Model->GetFileInfo(Model->index(Row, 0));
            if (!Item || !Item->storageEntry_ || Item->Name_ != "one.txt") continue;
            Keys << hc::workspace::SelectionKey(*Item->storageEntry_);
            Index = Grid->ViewIndex(Model->index(Row, 0));
        }
        QCOMPARE(Keys.size(), 2);
        Grid->RestoreSelection(Keys, Keys.front());
        bool Offered = false;
        QTimer Close;
        connect(&Close, &QTimer::timeout, main_, [&] {
            if (auto* Dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
                auto* Keep = Dialog->findChild<QRadioButton*>("hc.operation.keepStructure");
                Offered = Keep && Keep->isVisible() && Keep->isChecked();
                Dialog->reject();
            }
        });
        Close.start(30);
        QTest::keyClick(QApplication::focusWidget() ? QApplication::focusWidget() : Grid, Qt::Key_C, Qt::ControlModifier);
        QTest::qWait(120);
        Close.stop();
        auto Copy = Bridge->Dispatch("hc.file.copy", {{"destination", Out}, {"conflict", "replace"}}, "test", Index);
        QTRY_VERIFY_WITH_TIMEOUT(Copy.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready, 15000);
        const auto Answer = Copy.get();
        QVERIFY2(Answer.HasValue(), Answer.HasValue() ? "" : Answer.Failure().code_.c_str());
        QTest::qWait(400);
        qInfo() << "structure" << Offered << "flat" << Bytes(Target("one.txt")) << "a" << Bytes(Target("src/a/one.txt")) << "b" << Bytes(Target("src/b/one.txt"));
        QTRY_COMPARE_WITH_TIMEOUT(Bytes(Target("src/a/one.txt")), QByteArray("one\n"), 2500);
        QTRY_COMPARE_WITH_TIMEOUT(Bytes(Target("src/b/one.txt")), QByteArray("two\n"), 2500);
        QVERIFY(Offered && !QFileInfo::exists(Target("one.txt")));
        return;
    }
    if (Number == 4 || Number == 7) {
        if (Number == 4) {
            QVERIFY(Panel->Git()->Execute("hc.git.commitFiles"));
            QTRY_VERIFY_WITH_TIMEOUT(!Model->IsLoading() && !Find("src").isValid() && Find("view.cpp").isValid(), 10000);
        }
        QStringList Compared;
        std::shared_ptr<void> Lease;
        Panel->Git()->compareForTest_ = [&](const QStringList& Names, std::shared_ptr<void> Files) { Compared = Names; Lease = std::move(Files); };
        QVERIFY(Bridge->ExecuteCommand("hc.file.compare", Cursor("view.cpp")));
        QTRY_COMPARE_WITH_TIMEOUT(Compared.size(), 2, 10000);
        QCOMPARE(Bytes(Compared.front()), Number == 4 ? QByteArray("parent\n") : QByteArray("commit\n"));
        QCOMPARE(Bytes(Compared.back()), Number == 4 ? QByteArray("commit\n") : QByteArray("work\n"));
        if (Number == 4) {
            const auto Columns = Grid->ColumnProfile().columns_;
            QCOMPARE(Columns.at(2).title_, QString("v1.0"));
            QCOMPARE(Columns.at(3).title_, QString("main"));
        }
        Lease.reset();
        QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(Compared.front()), 3000);
        return;
    }
    if (Number == 5 || Number == 6 || Number == 14) {
        if (Number == 5) main_->Solo()->ShowOnly(Panel);
        if (Number == 6) {
            QVERIFY(Panel->Git()->Execute("hc.git.history"));
            QTRY_VERIFY_WITH_TIMEOUT(GitPanel::Page(Peer->GetFocusView(Peer->CurrentTabIndex())), 5000);
            Focus(Panel);
        }
        if (Number != 14) {
            QVERIFY(Bridge->ExecuteCommand("hc.viewer.quick", Cursor("view.cpp")));
            QTRY_VERIFY_WITH_TIMEOUT(Peer->findChild<G::DiffView*>(), 6000);
            if (Number == 5) {
                QTRY_VERIFY_WITH_TIMEOUT(Peer->findChild<G::DiffView*>()->isVisible(), 2000);
                QVERIFY(Panel->Git()->Execute("hc.viewer.close"));
                return;
            }
        }
        const auto Moved = Root.filePath("relocated");
        QTest::qWait(500);
        // 이력을 읽는 git 이 아직 그 폴더에서 돌고 있으면 옮기지 못한다. 끝난 뒤에는 옮겨져야 한다.
        QElapsedTimer Held;
        Held.start();
        // 검사 구문은 조건을 다시 평가하므로 옮긴 뒤에는 또 옮기지 않는다.
        bool Renamed = false;
        QTRY_VERIFY_WITH_TIMEOUT(Renamed || (Renamed = QDir().rename(Source, Moved)), 5000);
        qInfo() << "repository folder released after ms" << Held.elapsed();
        if (Number == 14) {
            RefreshKey();
            QTRY_VERIFY_WITH_TIMEOUT(Panel->findChild<QPushButton*>("hc.git.relocate")->isVisible(), 4000);
            QVERIFY(!main_->windowTitle().contains("git:"));
            QTRY_VERIFY_WITH_TIMEOUT(Panel->findChild<QLabel*>("hc.git.summary")->text().contains(tr("저장소를 찾지 못했습니다")), 4000);
        }
        return;
    }
    if (Number == 9) {
        Apply("extractContent", "filtered");
        QVERIFY(Go(Panel, AddressFor(Second, "src/a")));
        Focus(Panel);
        auto Copy = Bridge->Dispatch("hc.clipboard.copy", {}, "test", Cursor("one.txt"));
        QTRY_VERIFY_WITH_TIMEOUT(Copy.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready, 5000);
        QVERIFY(Copy.get().HasValue());
        Focus(Peer);
        auto Paste = Bridge->Dispatch("hc.clipboard.paste", {}, "test", {});
        QTRY_VERIFY_WITH_TIMEOUT(Paste.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready, 10000);
        QVERIFY(Paste.get().HasValue());
        QTRY_COMPARE_WITH_TIMEOUT(Bytes(Target("one.txt")), QByteArray("one\r\n"), 6000);
        const auto File = Model->GetFileInfo(Find("one.txt"));
        QVERIFY(File && File->storageEntry_);
        const auto& Entry = *File->storageEntry_;
        const auto Drop = Target("drop");
        QVERIFY(QDir().mkpath(Drop));
        Bridge->DropFiles({QString::fromStdString(Entry.locator_.root_)}, Drop, Qt::CopyAction, {{Entry, Model->ProviderFor(Entry), {}}});
        QTRY_COMPARE_WITH_TIMEOUT(Bytes(Target("drop/one.txt")), QByteArray("one\r\n"), 10000);
        QCOMPARE(QFileInfo(Target("one.txt")).lastModified(), QFileInfo(Target("drop/one.txt")).lastModified());
        return;
    }
    if (Number == 10 || Number == 30) {
        auto Open = Bridge->Dispatch("hc.navigate.enterFile", {}, "test", Cursor("files.zip"));
        QTRY_VERIFY_WITH_TIMEOUT(Open.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready, 15000);
        QVERIFY(Open.get().HasValue());
        QTRY_VERIFY_WITH_TIMEOUT(!Model->IsLoading() && Model->WorkspaceLocation().kind_ == hc::storage::LocatorKind::Archive, 4000);
        const auto Saved = Panel->CaptureWorkspace();
        if (Number == 30) Panel->NavigateHistory(-1);
        else Model->ChangeDirectory("..");
        QTRY_COMPARE_WITH_TIMEOUT(Panel->CurrentPath(), AddressFor(Second), 6000);
        QVERIFY(Panel->findChild<QWidget*>("hc.git.band")->isVisible());
        QCOMPARE(Saved.tabs_[Saved.active_].location_, ToLocator({Id, Second, {}, true}));
        QTRY_VERIFY_WITH_TIMEOUT(!Model->IsLoading() && Model->CanUseSnapshot() && Find("view.cpp").isValid(), 5000);
        QCOMPARE(Grid->ColumnProfile().title_, tr("커밋 폴더"));
        Focus(Panel);
        auto Copy = Bridge->Dispatch("hc.file.copy", {{"destination", Out}}, "test", Cursor("view.cpp"));
        QTRY_VERIFY_WITH_TIMEOUT(Copy.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready, 5000);
        QVERIFY(Copy.get().HasValue());
        QTRY_COMPARE_WITH_TIMEOUT(Bytes(Target("view.cpp")), QByteArray("commit\n"), 7000);
        return;
    }
    if (Number == 11) {
        RefreshKey();
        auto Profile = Grid->ColumnProfile();
        Profile.sorts_ = {{Profile.primaryNameId_, Qt::DescendingOrder}};
        QVERIFY(Grid->ApplyColumnProfile(Profile, CGridView::ApplyReason::Sync));
        QTest::qWait(900);
        QCOMPARE(Grid->ColumnProfile().sorts_, Profile.sorts_);
        return;
    }
    if (Number == 13 || Number == 15) {
        QVERIFY(Go(Peer, AddressFor(First)));
        auto* Link = Panel->findChild<QPushButton*>("hc.git.link");
        QTRY_VERIFY_WITH_TIMEOUT(Link && Link->isVisible() && Link->isChecked(), 5000);
        if (Number == 13) {
            Link->click();
            QVERIFY(Go(Panel, AddressFor(Second, "src")));
            QTest::qWait(500);
            QVERIFY(!Link->isChecked());
            Link->click();
            Model->ChangeDirectory("a");
            QTRY_COMPARE_WITH_TIMEOUT(Peer->CurrentPath(), AddressFor(First, "src/a"), 3500);
        } else {
            Focus(Panel);
            Cursor("view.cpp");
            main_->statusBar()->clearMessage();
            QTest::keyClick(QApplication::focusWidget() ? QApplication::focusWidget() : Grid, Qt::Key_C, Qt::ControlModifier);
            QTRY_VERIFY_WITH_TIMEOUT(main_->statusBar()->currentMessage().contains(tr("양쪽 모두 읽기 전용입니다")), 1000);
        }
        return;
    }
    if (Number == 18) {
        QVERIFY(Panel->Git()->Execute("hc.git.compareSides"));
        QTest::qWait(600);
        QVERIFY(Find("src").isValid());
        return;
    }
    if (Number == 19) {
        Model->ChangeDirectory("src\\a");
        QTRY_COMPARE_WITH_TIMEOUT(Panel->CurrentPath(), AddressFor(Second, "src/a"), 2200);
        Model->ChangeDirectory(".");
        QTest::qWait(200);
        QCOMPARE(Panel->CurrentPath(), AddressFor(Second, "src/a"));
        return;
    }
    if (Number == 20) {
        auto* Button = Panel->findChild<QPushButton*>("hc.git.changedOnly");
        QVERIFY(Button && !Button->isEnabled());
        Panel->Git()->SaveColumns(Model, Grid);
        auto Normal = Repository::Open(Source, hc::defaults::Git(), {});
        QVERIFY(Normal.HasValue());
        QVERIFY(Go(Panel, Address({Normal.Value()->Info().id_, Second, {}, true})));
        const auto Columns = Grid->ColumnProfile().columns_;
        for (const auto& Column : Columns) if (Column.fieldId_.endsWith(".1"))
            for (const auto& Width : Column.widths_) QVERIFY(!Width.hidden_);
        return;
    }
    if (Number == 21) {
        auto Delete = Bridge->Dispatch("hc.file.delete", {}, "test", Cursor("view.cpp"));
        QTRY_VERIFY_WITH_TIMEOUT(Delete.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready, 5000);
        const auto Result = Delete.get();
        QVERIFY(!Result.HasValue());
        QCOMPARE(Result.Failure().code_, std::string("git-read-only"));
        QCOMPARE(Bytes(Path("view.cpp")), QByteArray("work\n"));
        return;
    }

    if (Number == 1 || Number == 8 || Number == 22 || Number == 23) {
        const auto Tabs = Peer->TabCount();
        QVERIFY(Panel->Git()->Execute(Number == 22 ? "hc.git.fileHistory" : "hc.git.history", Cursor("view.cpp")));
        G::Page* Page = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((Page = GitPanel::Page(Peer->GetFocusView(Peer->CurrentTabIndex()))) && Page->CurrentDiff(), 12000);
        if (Number == 23) {
            Focus(Peer);
            auto* More = static_cast<QPushButton*>(nullptr);
            for (auto* Button : Page->findChildren<QPushButton*>()) if (Button->accessibleName() == tr("저장소 메뉴")) More = Button;
            QVERIFY(More);
            QTest::mouseClick(More, Qt::LeftButton);
            QTRY_VERIFY_WITH_TIMEOUT(QApplication::activePopupWidget(), 1500);
            auto* Menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            QVERIFY(Menu);
            QAction* Settings = nullptr;
            for (auto* Action : Menu->actions()) if (Action->text().contains(tr("Git 설정"))) Settings = Action;
            QVERIFY(Settings);
            bool Routed = false;
            QTimer Answer;
            connect(&Answer, &QTimer::timeout, main_, [&] {
                if (auto* Window = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
                    const auto* List = Window->findChild<QTreeWidget*>("hc.settings.git.trusted");
                    Routed = List && List->isVisible();
                    Window->reject();
                }
            });
            Answer.start(250);
            QTest::mouseClick(Menu, Qt::LeftButton, {}, Menu->actionGeometry(Settings).center());
            QTRY_VERIFY_WITH_TIMEOUT(Routed, 3500);
            Answer.stop();
            Focus(Peer);
            QVERIFY(Page->Execute("hc.viewer.quick"));
            G::DiffView* Preview = nullptr;
            QTRY_VERIFY_WITH_TIMEOUT((Preview = Panel->findChild<G::DiffView*>()) && Preview->Title().contains("view.cpp"), 3500);
            auto* Commits = Page->findChild<QAbstractItemView*>("hc.git.history.commits");
            QVERIFY(Commits && Commits->model()->rowCount() >= 2);
            bool Cleared = false;
            const auto Changed = connect(Page, &G::Page::sigSelectionChanged, main_, [&] {
                if (!Page->CurrentDiff()) Cleared = Preview->Title() == tr("차이") && Preview->StatusRight().isEmpty();
            });
            const auto Disconnect = qScopeGuard([&] { QObject::disconnect(Changed); });
            Commits->setFocus();
            QTest::keyClick(Commits, Qt::Key_Down);
            QTRY_VERIFY_WITH_TIMEOUT(Cleared, 2500);
            QTRY_VERIFY_WITH_TIMEOUT(Page->CurrentDiff().has_value() && Preview->Title() != tr("차이"), 5000);
            return;
        }
        if (Number == 8) {
            hc::test::WriteFile(Target("renamed.cpp"), "old");
            bool Answered = false;
            QTimer Answers;
            connect(&Answers, &QTimer::timeout, main_, [&] {
                auto* Dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if (!Dialog) return;
                if (auto* Field = Dialog->findChild<QLineEdit*>("hc.operation.editor")) {
                    Field->setText(Target("renamed.cpp"));
                    auto* Mode = Dialog->findChild<QComboBox*>("hc.operation.targetMode");
                    Mode->setCurrentIndex(Mode->findData("name"));
                    auto* Policy = Dialog->findChild<QComboBox*>("hc.operation.conflict");
                    Policy->setCurrentIndex(Policy->findData("replace"));
                    Answered = true;
                    Dialog->findChild<QPushButton*>("hc.dialog.accept")->click();
                } else Dialog->reject();
            });
            Answers.start(50);
            emit Page->sigCopy(Id, Second, {"view.cpp"});
            QVERIFY(Answered);
            QTRY_COMPARE_WITH_TIMEOUT(Bytes(Target("renamed.cpp")), QByteArray("commit\n"), 5000);
            return;
        }
        Focus(Peer);
        auto* List = Page->findChild<QWidget*>(Number == 22 ? "hc.git.fileHistory.versions" : "hc.git.history.files");
        QVERIFY(List);
        QStringList Missed;
        const auto Check = [&](bool Good, const QString& Name) { if (!Good) Missed << Name; };
        const auto Send = [&](int Key, Qt::KeyboardModifiers Modifiers = {}) {
            List->setFocus();
            QTest::keyClick(List, Qt::Key(Key), Modifiers);
            QTest::qWait(120);
        };
        if (auto* Find = Page->findChild<QWidget*>("hc.git.history.find")) {
            if (auto* Input = Find->findChild<QLineEdit*>()) {
                Input->setFocus();
                QTest::keyClicks(Input, "abc");
                QTest::keyClick(Input, Qt::Key_Backspace);
                Check(Input->text() == "ab", "input");
                QTest::keyClick(Input, Qt::Key_A, Qt::ControlModifier);
                QTest::keyClick(Input, Qt::Key_Delete);
                Check(Input->text().isEmpty(), "edit");
                QTest::qWait(400);
            }
        }
        // 실제 페이지까지 키를 보내되 외부 앱을 열지 않고 페이지가 내보내는 요청을 관찰한다.
        QObject::disconnect(Page, &G::Page::sigCompare, nullptr, nullptr);
        QObject::disconnect(Page, &G::Page::sigView, nullptr, nullptr);
        QObject::disconnect(Page, &G::Page::sigOpenCommit, nullptr, nullptr);
        QSignalSpy View(Page, &G::Page::sigView), Compare(Page, &G::Page::sigCompare), Open(Page, &G::Page::sigOpenCommit);
        Send(Qt::Key_F3);
        Check(!View.isEmpty(), "F3");
        Send(Qt::Key_O, Qt::ControlModifier);
        Check(!Compare.isEmpty(), "Ctrl+O");
        Send(Qt::Key_H, Qt::ControlModifier | Qt::AltModifier);
        Check(!Open.isEmpty(), "Ctrl+Alt+H");
        QSignalSpy Updates(Page, &G::Page::sigChanged);
        Send(Qt::Key_F5);
        Check(QTest::qWaitFor([&] { return !Updates.isEmpty() && Page->CurrentDiff().has_value(); }, 1700), "F5");
        Send(Qt::Key_Q, Qt::ControlModifier);
        Check(QTest::qWaitFor([&] { return Panel->findChild<G::DiffView*>() != nullptr; }, 800), "Ctrl+Q");
        Send(Qt::Key_Tab);
        Check(Panel->property("hc.activePanel").toBool(), "Tab");
        if (auto* Diff = Panel->findChild<G::DiffView*>()) {
            Diff->setFocus();
            QTest::keyClick(Diff, Qt::Key_Q, Qt::ControlModifier);
            QTest::qWait(120);
            Check(!Panel->findChild<G::DiffView*>(), "close preview");
        }
        Focus(Peer);
        bool Drive = false;
        QTimer Dismiss;
        connect(&Dismiss, &QTimer::timeout, main_, [&] {
            if (auto* Popup = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
                Drive = true;
                Popup->close();
            }
        });
        Dismiss.start(20);
        Send(Qt::Key_F1, Qt::AltModifier);
        Dismiss.stop();
        Check(Drive, "Alt+F1");
        const auto Was = Peer->CurrentTabIndex();
        Focus(Peer);
        Send(Qt::Key_Tab, Qt::ControlModifier);
        Check(Was != Peer->CurrentTabIndex(), "Ctrl+Tab");
        if (Peer->CurrentTabIndex() != Was) {
            QTest::keyClick(QApplication::focusWidget() ? QApplication::focusWidget() : Peer, Qt::Key_Tab, Qt::ControlModifier);
            QTest::qWait(160);
        }
        if (GitPanel::Page(Peer->GetFocusView(Peer->CurrentTabIndex())) == Page) {
            Focus(Peer);
            Send(Qt::Key_W, Qt::ControlModifier);
        }
        Check(Peer->TabCount() == Tabs, "Ctrl+W");
        QVERIFY2(Missed.isEmpty(), qPrintable(Missed.join(", ")));
    }
}
