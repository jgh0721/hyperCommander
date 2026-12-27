/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

// SmbTests의 실제 창과 복사 작업을 쓴다. 원격 서버에는 접속하지 않는다.
void exerciseGitPanel()
{
    using namespace hc::git;
    QVERIFY(localOnly_);
    QTemporaryDir Root;
    QVERIFY(Root.isValid());
    const auto RepositoryPath = Root.filePath("PhotoNote");
    const auto Destination = Root.filePath("copied");
    QVERIFY(QDir().mkpath(RepositoryPath));
    QVERIFY(QDir().mkpath(Destination));
    const auto Path = [&](const QString& Name) { return QDir(RepositoryPath).filePath(Name); };
    const auto Git = [&](const QStringList& Arguments) { return hc::test::RunGit(RepositoryPath, Arguments); };
    Git({"init", "-q"});
    const QByteArray Old("old\0bytes\r\n", 11);
    hc::test::WriteFile(Path("src/view.cpp"), "void show() { return; }\n");
    hc::test::WriteFile(Path("src/legacy.cpp"), Old);
    hc::test::WriteFile(Path("src/이름 #1/cache.hpp"), "untouched");
    for (const auto& Name : {"app.cpp", "app.hpp", "cache.cpp", "cache.hpp", "gridView.cpp", "infoPanel.cpp", "infoPanel.hpp",
                            "legacy.hpp", "main.cpp", "settingsPage.cpp", "strings.rc", "tileView.hpp", "view.hpp"})
        hc::test::WriteFile(Path("src/" + QString::fromLatin1(Name)), QByteArray(2400, 'c'));
    const auto First = hc::test::Commit(RepositoryPath, tr("v1.4.0 버전을 확정한다"), 1);
    Git({"tag", "v1.4.0"});
    QVERIFY(QFile::remove(Path("src/legacy.cpp")));
    hc::test::WriteFile(Path("src/view.cpp"), "void show() { paint(); }\n");
    hc::test::WriteFile(Path("src/added.cpp"), "addition\n");
    hc::test::WriteFile(Path("extra/single.txt"), "second\n");
    const auto Second = hc::test::Commit(RepositoryPath, tr("보기 함수를 변경한다"), 2);
    const auto Bytes = [](const QString& Path) {
        QFile File(Path);
        return File.open(QIODevice::ReadOnly) ? File.readAll() : QByteArray{};
    };
    const auto IndexBefore = Bytes(Path(".git/index")), HeadBefore = Bytes(Path(".git/HEAD"));
    const auto StatusBefore = Git({"--no-optional-locks", "status", "--porcelain"});
    auto* Panel = panels_.front();
    auto* Peer = panels_.back();
    auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
    QVERIFY(Bridge);
    const auto Go = [&](CmpPanel* P, const QString& Folder) {
        P->ChangeCurrentPath(Folder, {});
        return QTest::qWaitFor([&] {
            auto* M = qobject_cast<CFSModel*>(model(P));
            return M && M->GetRoot() && !M->IsLoading() && !M->HasPlaceholder() && M->CanUseSnapshot()
                && (IsGit(Folder) ? P->CurrentPath() == Folder :
                    QDir::cleanPath(QDir::fromNativeSeparators(P->CurrentPath())) == QDir::cleanPath(QDir::fromNativeSeparators(Folder)));
        }, 20000);
    };
    const auto Find = [&](const QString& Name) {
        auto* M = model(Panel);
        for (int I = 0; M && I < M->rowCount(); ++I) {
            const auto At = M->index(I, 0);
            const auto Item = M->GetFileInfo(At);
            if (Item && Item->Name_ == Name) return At;
        }
        return QModelIndex{};
    };
    QVERIFY(Go(Peer, Path("src")));
    auto* Branch = Peer->findChild<QPushButton*>("hc.git.branch");
    QVERIFY(Branch);
    QTRY_VERIFY_WITH_TIMEOUT(!Branch->isHidden() && Branch->text() == "main", 15000);
    // 명령 이름을 기준으로 편집 뒤에 붙이고 편집 명령이 없으면 끝에 붙인다.
    for (bool Edit : {true, false}) {
        QMenu Menu;
        Menu.addAction("A")->setProperty("hc.commandId", Edit ? "hc.file.edit" : "hc.viewer.open");
        Menu.addAction("B");
        Peer->Git()->ContextMenu(&Menu, {});
        auto* Sub = Menu.findChild<QMenu*>("hc.git.localFileMenu");
        QVERIFY(Sub);
        QCOMPARE(Menu.actions().indexOf(Sub->menuAction()), Edit ? 1 : 2);
    }
    // 테스트 저장소 안에 진행 숫자만 만든다. 명령으로 리베이스하거나 외부 웹 페이지에 연결하지 않는다.
    hc::test::WriteFile(Path(".git/rebase-merge/msgnum"), "3\n");
    hc::test::WriteFile(Path(".git/rebase-merge/end"), "5\n");
    Peer->Git()->ReloadSettings();
    QTRY_COMPARE_WITH_TIMEOUT(Branch->property("detail").toString(), tr("리베이스 3 / 5"), 10000);
    QVERIFY(QFile::remove(Path(".git/rebase-merge/end")));
    Peer->Git()->ReloadSettings();
    QTRY_COMPARE_WITH_TIMEOUT(Branch->property("detail").toString(), tr("리베이스 중"), 10000);
    QVERIFY(QFile::remove(Path(".git/rebase-merge/msgnum")));
    QVERIFY(QDir().rmdir(Path(".git/rebase-merge")));
    Peer->Git()->ReloadSettings();
    QTRY_VERIFY_WITH_TIMEOUT(!Branch->isHidden() && Branch->property("detail").toString().isEmpty(), 10000);
    Git({"remote", "add", "origin", "https://github.example.invalid/demo/PhotoNote.git"});
    Branch->click();
    auto* LocalMenu = Peer->findChild<QMenu*>("hc.git.branchMenu");
    QVERIFY(LocalMenu);
    auto* Link = LocalMenu->findChild<QAction*>("hc.git.webPage");
    QVERIFY(Link);
    QTRY_VERIFY_WITH_TIMEOUT(Link->isEnabled(), 10000);
    LocalMenu->close();
    Git({"remote", "remove", "origin"});
    QString Id;
    {
        const auto Opened = hc::git::Repository::Open(RepositoryPath, hc::defaults::Git(), {});
        QVERIFY(Opened.HasValue());
        Id = Opened.Value()->Info().id_;
    }
    RepositoryRegistry::Shared().NoteOpened(Id, {First, "v1.4.0", "refs/tags/v1.4.0", QDateTime::currentDateTimeUtc()});
    QTRY_VERIFY_WITH_TIMEOUT(RepositoryRegistry::Shared().Opened(Id, First).value_or(RecentCommit{}).label_ == "v1.4.0", 5000);
    const Location Top{Id, First, {}, true}, Src{Id, First, "src", true}, Next{Id, Second, "src", true};
    QVERIFY(Go(Panel, Address(Top)));
    auto* Grid = qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex()));
    QVERIFY(Grid);
    QVERIFY(Find("src").isValid());
    Panel->ReturnOnCurrentTab(Grid->ViewIndex(Find("src")));
    QTRY_VERIFY_WITH_TIMEOUT(Panel->CurrentPath() == Address(Src) && Find("legacy.cpp").isValid(), 15000);
    auto* M = qobject_cast<CFSModel*>(model(Panel));
    QVERIFY(M && !M->GetRoot()->WriteProvider() && !M->GetRoot()->IsRemote());
    QTRY_VERIFY_WITH_TIMEOUT(M->property("hc.git.values").toHash().contains("done"), 15000);
    QCOMPARE(Grid->ColumnProfile().title_, tr("커밋 폴더"));
    QCOMPARE(Grid->ColumnProfile().columns_.size(), 4);
    auto* Flat = Panel->findChild<QAbstractButton*>("hc.panelFlat");
    QVERIFY(Flat && !Flat->isEnabled() && Flat->toolTip().contains(tr("로컬 또는 SMB")));
    QVERIFY(Panel->Git()->Blocked("hc.file.rename"));
    QVERIFY(Panel->Git()->Blocked("hc.file.edit"));
    emit Panel->sig_NotifyPanelActivated();
    QVERIFY(Bridge->ExecuteCommand("hc.file.delete", Grid->ViewIndex(Find("legacy.cpp"))));
    auto* Delete = Bridge->Action("hc.file.delete");
    QVERIFY(Delete);
    QTRY_VERIFY(!Delete->isEnabled());
    emit Peer->sig_NotifyPanelActivated();
    QTRY_VERIFY(Delete->isEnabled());
    emit Panel->sig_NotifyPanelActivated();
    QTRY_VERIFY(!Delete->isEnabled());
    {
        hc::ui::FileOperationDialogRequest Input;
        Input.command_ = "hc.file.copy";
        Input.source_ = Address(Src);
        Input.names_ = {"legacy.cpp"};
        Input.initialValue_ = Destination;
        Input.nativeDestination_ = true;
        hc::ui::FileOperationDialog Dialog(Input, main_);
        auto* Date = Dialog.findChild<QComboBox*>("hc.git.date");
        auto* Filtered = Dialog.findChild<QRadioButton*>("hc.git.filtered");
        QVERIFY(Date && Filtered);
        QCOMPARE(Date->currentData().toString(), QString("last"));
        QVERIFY(!Filtered->isChecked());
        Input.source_ = RepositoryPath;
        hc::ui::FileOperationDialog Local(Input, main_);
        QVERIFY(!Local.findChild<QComboBox*>("hc.git.date"));
    }
    QMenu Menu;
    QVERIFY(Panel->Git()->ContextMenu(&Menu, Grid->ViewIndex(Find("view.cpp"))));
    QVERIFY(Menu.findChild<QAction*>("hc.file.rename"));
    QVERIFY(!Menu.findChild<QAction*>("hc.file.rename")->isEnabled());
    QVERIFY(Panel->Git()->Execute("hc.git.copyAddress"));
    QCOMPARE(QApplication::clipboard()->text(), Address(Src));
    const auto ViewIndex = [&] { return Grid->ViewIndex(Find("view.cpp")); };
    // 복사 뒤의 양쪽 목록 새로 고침과 별도로 안정된 원본에서 세 명령을 확인한다.
    const auto ViewPath = Address(ChildOf(Src, "view.cpp", false));
    QTRY_VERIFY_WITH_TIMEOUT(!M->IsLoading() && ViewIndex().isValid() &&
        M->property("hc.git.values").toHash().value(ViewPath).toHash().value("1").toString() == tr("다름"), 15000);
    Panel->SetFocusView(Panel->CurrentTabIndex());
    emit Panel->sig_NotifyPanelActivated();
    QVERIFY(Panel->property("hc.activePanel").toBool());
    QVERIFY(Bridge->ExecuteCommand("hc.viewer.quick", ViewIndex()));
    QTRY_VERIFY_WITH_TIMEOUT(Peer->findChild<hc::git::ui::DiffView*>(), 10000);
    QVERIFY(Panel->Git()->Execute("hc.viewer.close"));
    Panel->SetFocusView(Panel->CurrentTabIndex());
    emit Panel->sig_NotifyPanelActivated();
    QTRY_VERIFY_WITH_TIMEOUT(!M->IsLoading() && ViewIndex().isValid(), 10000);
    QVERIFY(Bridge->ExecuteCommand("hc.viewer.open", ViewIndex()));
    QPointer<QDialog> Full;
    QTRY_VERIFY_WITH_TIMEOUT((Full = main_->findChild<QDialog*>("hc.document.workspace")), 15000);
    auto* Viewer = Full->findChild<QtPluginViewerSurface*>();
    QVERIFY(Viewer);
    if (QGuiApplication::platformName() == "offscreen") {
        // WLX는 플러그인 프로세스에 실제 HWND를 줘야 한다. 비화면 시험에서는
        // F3으로 연 워크스페이스와 그 입력 공급자가 읽은 버전까지 검증한다.
        const auto File = M->GetFileInfo(Find("view.cpp"));
        QVERIFY(File && File->storageEntry_);
        auto Source = std::make_shared<hc::storage::ProviderContentSource>(M->ProviderFor(*File->storageEntry_), *File->storageEntry_);
        auto Content = QtConcurrent::run([Source] {
            auto Stream = Source->OpenRead({}).get();
            if (!Stream.HasValue()) return QByteArray(Stream.Failure().code_.c_str());
            auto Part = Stream.Value()->Read(256, {}).get();
            return Part.HasValue() ? QByteArray(reinterpret_cast<const char*>(Part.Value().bytes_.data()), qsizetype(Part.Value().bytes_.size()))
                : QByteArray(Part.Failure().code_.c_str());
        });
        QTRY_VERIFY_WITH_TIMEOUT(Content.isFinished(), 15000);
        QCOMPARE(Content.result(), QByteArray("void show() { return; }\n"));
    } else {
        QTRY_VERIFY_WITH_TIMEOUT(Viewer->IsReady(), 15000);
        const auto Documents = [&] { return Viewer->Details().documentState_["documents"].toArray(); };
        QTRY_COMPARE_WITH_TIMEOUT(Documents().size(), 1, 15000);
        QTRY_VERIFY_WITH_TIMEOUT(!Documents().first().toObject()["loading"].toBool(), 15000);
        QVERIFY(Documents().first().toObject()["error"].toString().isEmpty());
    }
    Full->close();
    QTRY_VERIFY_WITH_TIMEOUT(Full.isNull() || Full->isHidden(), 10000);
    emit Panel->sig_NotifyPanelActivated();
    QStringList Compared;
    std::shared_ptr<void> Lease;
    Panel->Git()->compareForTest_ = [&](const QStringList& Names, std::shared_ptr<void> Files) {
        Compared = Names;
        Lease = std::move(Files);
    };
    const auto Reset = qScopeGuard([&] { Panel->Git()->compareForTest_ = {}; });
    QVERIFY(Bridge->ExecuteCommand("hc.file.compare", ViewIndex()));
    QTRY_COMPARE_WITH_TIMEOUT(Compared.size(), 2, 15000);
    QCOMPARE(Bytes(Compared[0]), QByteArray("void show() { return; }\n"));
    QCOMPARE(Bytes(Compared[1]), QByteArray("void show() { paint(); }\n"));
    for (const auto& File : Compared)
        QVERIFY(GetFileAttributesW(reinterpret_cast<LPCWSTR>(File.utf16())) & FILE_ATTRIBUTE_READONLY);
    Lease.reset();
    QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(Compared[0]) && !QFileInfo::exists(Compared[1]), 5000);
    Panel->SetFocusView(Panel->CurrentTabIndex());
    emit Panel->sig_NotifyPanelActivated();
    const auto Sub = ChildOf(Src, QStringLiteral("이름 #1").toUtf8(), true);
    QVERIFY(Go(Panel, Address(Sub)));
    M->ChangeDirectory("..");
    QTRY_VERIFY_WITH_TIMEOUT(!M->IsLoading() && Panel->CurrentPath() == Address(Src), 15000);
    Panel->NavigateHistory(-1);
    QTRY_VERIFY_WITH_TIMEOUT(!M->IsLoading() && Panel->CurrentPath() == Address(Sub) && Find("cache.hpp").isValid(), 15000);
    Panel->NavigateHistory(1);
    QTRY_VERIFY_WITH_TIMEOUT(!M->IsLoading() && Panel->CurrentPath() == Address(Src) && Find("legacy.cpp").isValid(), 15000);
    emit Panel->sig_NotifyPanelActivated();
    auto Copy = Bridge->Dispatch("hc.file.copy", {{"destination", Destination}}, "test", Grid->ViewIndex(Find("legacy.cpp")));
    QTRY_VERIFY_WITH_TIMEOUT(Copy.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready, 20000);
    const auto Result = Copy.get();
    QVERIFY2(Result.HasValue(), Result.HasValue() ? "" : Result.Failure().code_.c_str());
    QTRY_COMPARE_WITH_TIMEOUT(Bytes(QDir(Destination).filePath("legacy.cpp")), Old, 20000);
    QTRY_VERIFY_WITH_TIMEOUT(!M->IsLoading() && Find("view.cpp").isValid(), 15000);
    QVERIFY(Go(Peer, Destination));
    emit Panel->sig_NotifyPanelActivated();
    QTRY_VERIFY_WITH_TIMEOUT(!M->IsLoading() && M->CanUseSnapshot() && Find("view.cpp").isValid(), 10000);
    auto Clipboard = Bridge->Dispatch("hc.clipboard.copy", {}, "test", Grid->ViewIndex(Find("view.cpp")));
    QTRY_VERIFY_WITH_TIMEOUT(Clipboard.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready, 10000);
    const auto ClipResult = Clipboard.get();
    QVERIFY2(ClipResult.HasValue(), ClipResult.HasValue() ? "" : qPrintable(QString("%1 loading=%2 snapshot=%3 provider=%4 tabs=%5/%6 same=%7")
        .arg(QString::fromStdString(ClipResult.Failure().code_)).arg(M->IsLoading()).arg(M->CanUseSnapshot()).arg(M->ProviderEnabled())
        .arg(Panel->CurrentTabIndex()).arg(Panel->TabCount()).arg(model(Panel) == M)));
    QVERIFY(Bridge->HasFileClipboard());
    QVERIFY(!QApplication::clipboard()->mimeData()->hasUrls());
    emit Peer->sig_NotifyPanelActivated();
    auto Paste = Bridge->Dispatch("hc.clipboard.paste", {}, "test", {});
    QTRY_VERIFY_WITH_TIMEOUT(Paste.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready, 10000);
    QVERIFY(Paste.get().HasValue());
    QTRY_COMPARE_WITH_TIMEOUT(Bytes(QDir(Destination).filePath("view.cpp")), QByteArray("void show() { return; }\n"), 15000);
    Bridge->CancelClipboard();
    emit Panel->sig_NotifyPanelActivated();
    QVERIFY(Panel->Git()->Execute("hc.git.changedOnly"));
    QTRY_VERIFY_WITH_TIMEOUT(!M->IsLoading() && Find("added.cpp").isValid() && Find("legacy.cpp").isValid(), 15000);
    QVERIFY(!Find("app.cpp").isValid());
    auto Addition = Bridge->Dispatch("hc.file.copy", {{"destination", Destination}}, "test", Grid->ViewIndex(Find("added.cpp")));
    QTRY_VERIFY_WITH_TIMEOUT(Addition.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready, 15000);
    QVERIFY(Addition.get().HasValue());
    QTRY_COMPARE_WITH_TIMEOUT(Bytes(QDir(Destination).filePath("src/added.cpp")), QByteArray("addition\n"), 15000);
    QVERIFY(Panel->Git()->Execute("hc.git.changedOnly"));
    QTRY_VERIFY_WITH_TIMEOUT(Find("app.cpp").isValid() && !M->IsLoading(), 15000);
    QVERIFY(Go(Peer, Address(Next)));
    QTRY_VERIFY_WITH_TIMEOUT(!Panel->findChild<QPushButton*>("hc.git.link")->isHidden(), 15000);
    QVERIFY(Panel->findChild<QPushButton*>("hc.git.link")->isChecked());
    QVERIFY(Panel->Git()->Blocked("hc.file.copy"));
    QCOMPARE(QDir::fromNativeSeparators(Panel->Git()->WorkingDirectory()), QDir::fromNativeSeparators(RepositoryPath));
    QVERIFY(Go(Panel, Address(Sub)));
    QTRY_VERIFY_WITH_TIMEOUT(Peer->CurrentPath() == Address(Location{Id, Second, Sub.path_, true}) && !model(Peer)->IsLoading(), 15000);
    QVERIFY(Go(Peer, Address(Location{Id, Second, "extra", true})));
    QTRY_VERIFY_WITH_TIMEOUT(Panel->CurrentPath() == Address(Top) && Find("src").isValid(), 15000);
    QVERIFY(Panel->Git()->Execute("hc.git.linkPanels"));
    QVERIFY(Go(Panel, Address(Src)));
    const auto Saved = Panel->CaptureWorkspace();
    QCOMPARE(Saved.tabs_[Saved.active_].location_, ToLocator(Src));
    Panel->AddTab();
    QTRY_VERIFY_WITH_TIMEOUT(Panel->CurrentPath() == Address(Src) && Find("legacy.cpp").isValid(), 15000);
    Panel->CloseTab();
    Panel->RestoreWorkspace(Saved);
    QTRY_VERIFY_WITH_TIMEOUT(Panel->CurrentPath() == Address(Src) && Find("legacy.cpp").isValid(), 15000);
    QVERIFY(Go(Peer, Destination));
    const auto Tabs = Peer->TabCount();
    QVERIFY(Panel->Git()->Execute("hc.git.history"));
    QTRY_COMPARE_WITH_TIMEOUT(Peer->TabCount(), Tabs + 1, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(GitPanel::Page(Peer->GetFocusView(Peer->CurrentTabIndex())), 5000);
    const auto History = Peer->CaptureWorkspace();
    QCOMPARE(History.tabs_[History.active_].view_["system"].toObject()["kind"].toString(), QString("git"));
    QVERIFY(main_->SwapPanels());
    QVERIFY(main_->SwapPanels());
    main_->Solo()->ShowOnly(Peer->objectName() == "cmpRightPanel" ? 1 : 0);
    main_->Solo()->ShowBoth();
    Peer->CloseTab();
    QCOMPARE(Peer->TabCount(), Tabs);
    QCOMPARE(Bytes(Path(".git/HEAD")), HeadBefore);
    QCOMPARE(Bytes(Path(".git/index")), IndexBefore);
    QCOMPARE(Git({"--no-optional-locks", "status", "--porcelain"}), StatusBefore);
    QCOMPARE(Bytes(Path("src/view.cpp")), QByteArray("void show() { paint(); }\n"));
    // 시험 저장소의 브랜치만 움직인다. 열어 둔 커밋은 사용자가 누를 때까지 바뀌면 안 된다.
    RepositoryRegistry::Shared().NoteOpened(Id, {Second, "main", "refs/heads/main", QDateTime::currentDateTimeUtc()});
    QTRY_VERIFY_WITH_TIMEOUT(RepositoryRegistry::Shared().Opened(Id, Second).value_or(RecentCommit{}).label_ == "main", 5000);
    QVERIFY(Go(Panel, Address(Next)));
    const auto Third = hc::test::Commit(RepositoryPath, tr("최신 버전"), 3);
    Panel->RefreshSource(Panel->CurrentTabIndex());
    auto* Latest = Panel->findChild<QPushButton*>("hc.git.latest");
    QTRY_VERIFY_WITH_TIMEOUT(Latest && Latest->isVisible(), 15000);
    QCOMPARE(Panel->CurrentPath(), Address(Next));
    Latest->click();
    const auto NewAddress = Address(Location{Id, Third, "src", true});
    QTRY_VERIFY_WITH_TIMEOUT(Panel->CurrentPath() == NewAddress && Find("view.cpp").isValid(), 15000);
    QVERIFY(Go(Panel, Destination));
    QTRY_VERIFY_WITH_TIMEOUT(Flat->isEnabled() && !Flat->toolTip().contains(tr("커밋 폴더")), 5000);
    // 재시작 시 열려 있는 창이나 cat-file 작업이 없는 저장소가 옮겨진 경우를 재현한다.
    const auto Prior = Root.filePath("BeforeMove"), Moved = Root.filePath("Moved");
    Git({"clone", "--quiet", "--local", "--no-hardlinks", RepositoryPath, Prior});
    QVERIFY(QFileInfo::exists(QDir(Prior).filePath(".git/HEAD")));
    QVERIFY(RepositoryRegistry::Shared().Move(Id, Prior, QDir(Prior).filePath(".git")));
    QVERIFY(QDir().rename(Prior, Moved));
    QVERIFY(!QFileInfo::exists(Prior));
    Panel->RestoreWorkspace(Saved);
    auto* Choose = Panel->findChild<QPushButton*>("hc.git.relocate");
    QTRY_VERIFY_WITH_TIMEOUT(Choose && Choose->isVisible(), 15000);
    Choose->click();
    auto* Dialog = Panel->findChild<QFileDialog*>("hc.git.relocateDialog");
    QVERIFY(Dialog);
    // 운영체제의 폴더 선택 창은 따로 스레드에서 뜬다. 뜨기 전에 없애면 Qt가 지워진 창을 연다.
    if (QGuiApplication::platformName() == "windows") {
        QTRY_VERIFY_WITH_TIMEOUT(FindWindowW(L"#32770", reinterpret_cast<LPCWSTR>(Dialog->windowTitle().utf16())), 10000);
        QTest::qWait(300);
    }
    Dialog->fileSelected(Moved);
    Dialog->reject();
    QTRY_VERIFY_WITH_TIMEOUT(Find("legacy.cpp").isValid(), 15000);
    QCOMPARE(Panel->CurrentPath(), Address(Src));
    QCOMPARE(QFileInfo(RepositoryRegistry::Shared().Find(Id)->path_), QFileInfo(Moved));
    QVERIFY(Go(Peer, unc_));
    QVERIFY(Go(Panel, unc_));
}

void measureGitPanel()
{
    QVERIFY(localOnly_);
    auto* Panel = panels_.front();
    auto& Store = hc::settings::AppSettings();
    const auto Previous = Store.Read(hc::settings::Section::General).toObject();
    const auto Restore = qScopeGuard([&] {
        Store.Put(hc::settings::Section::General, Previous);
        Panel->Git()->ReloadSettings();
    });
    for (const int Count : {10000, 100000}) {
        QTemporaryDir Temp;
        QVERIFY(Temp.isValid());
        const auto Folder = Temp.filePath("files");
        QVERIFY(QDir().mkpath(Folder));
        for (int I = 0; I < Count; ++I) {
            QFile File(QDir(Folder).filePath(QString::number(I) + ".txt"));
            QVERIFY(File.open(QIODevice::NewOnly | QIODevice::WriteOnly));
        }
        QVERIFY(!hc::git::FindCandidate(Folder));
        for (auto* Side : panels_) Side->ChangeCurrentPath(Temp.path(), {});
        QTest::qWait(800);
        const auto Processes = hc::git::StartedProcessCount();
        QList<qint64> Deltas, EnabledTimes, DisabledTimes;
        const auto Run = [&](bool Enabled) -> qint64 {
            auto General = Previous;
            auto Options = hc::defaults::Git();
            Options["branchButton"] = Enabled;
            General["git"] = Options;
            Store.Put(hc::settings::Section::General, General);
            Panel->Git()->ReloadSettings();
            Panel->ChangeCurrentPath(Temp.path(), {});
            auto* Model = qobject_cast<CFSModel*>(model(Panel));
            if (!QTest::qWaitFor([&] { return Model && !Model->IsLoading() && Model->EntryCount() < Count; }, 20000)) return -1;
            QElapsedTimer Watch;
            Watch.start();
            Panel->ChangeCurrentPath(Folder, {});
            return QTest::qWaitFor([&] { return !Model->IsLoading() && Model->EntryCount() >= Count; }, 90000) ? Watch.elapsed() : -1;
        };
        for (int Pair = 0; Pair < 21; ++Pair) {
            const auto A = Run(Pair % 2 != 0);
            const auto B = Run(Pair % 2 == 0);
            QVERIFY(A >= 0 && B >= 0);
            if (Pair) {
                const auto On = Pair % 2 ? A : B;
                const auto Off = Pair % 2 ? B : A;
                EnabledTimes << On;
                DisabledTimes << Off;
                Deltas << On - Off;
            }
        }
        std::sort(Deltas.begin(), Deltas.end());
        std::sort(EnabledTimes.begin(), EnabledTimes.end());
        std::sort(DisabledTimes.begin(), DisabledTimes.end());
        qInfo() << "Git panel" << Count << "off/on p95 ms" << DisabledTimes[18] << EnabledTimes[18]
            << "p95 difference" << EnabledTimes[18] - DisabledTimes[18] << "processes" << hc::git::StartedProcessCount() - Processes;
        qInfo() << "Git panel" << Count << "paired off/on ms p95" << Deltas[18] << "deltas" << Deltas;
        QCOMPARE(hc::git::StartedProcessCount(), Processes);
        for (auto* Side : panels_) {
            Side->ChangeCurrentPath(unc_, {});
            QTRY_VERIFY_WITH_TIMEOUT(!model(Side)->IsLoading(), 20000);
        }
    }
}

// 같은 저장소에서도 Git 주소는 인코딩되고 압축 항목은 표시 이름을 그대로 쓴다.
void exerciseGitArchive()
{
    namespace S = hc::storage;
    namespace O = hc::operations;
    QTemporaryDir Temp;
    QVERIFY(Temp.isValid());
    const auto Source = Temp.filePath("repo");
    const auto Target = Temp.filePath("out");
    QVERIFY(QDir().mkpath(Source) && QDir().mkpath(Target));
    const auto Git = [&](const QStringList& Args, const QByteArray& In = {}) {
        return hc::test::RunGit(Source, Args, In).trimmed();
    };
    Git({"init", "-q"});
    const QString Member = QStringLiteral("src/자료 1#%/한 글.txt");
    const QByteArray Contents("archive\n");
    hc::test::WriteFile(QDir(Source).filePath(Member), Contents);
    const auto First = hc::test::Commit(Source, "archive", 1);
    // Windows에 생성할 수 없는 이름은 작업 트리에 쓰지 않고 시험용 트리에만 넣는다.
    const auto Blob = Git({"hash-object", "-w", "--stdin"}, Contents);
    const auto Mixed = Git({"mktree"}, "100644 blob " + Blob + "\taux.md\n160000 commit " + First +
        "\tmodule\n100644 blob " + Blob + "\tvalid.txt\n");
    const auto Tree = Git({"mktree"}, "040000 tree " + Mixed + "\titems\n");
    const auto Second = Git({"commit-tree", QString::fromLatin1(Tree), "-m", "mixed"});
    auto Opened = hc::git::Repository::Open(Source, hc::defaults::Git(), {});
    QVERIFY(Opened.HasValue());
    const auto Repo = Opened.Value();
    auto Provider = hc::git::MakeProvider(Repo, First);
    const hc::git::Location Src{Repo->Info().id_, First, "src", true};
    const auto Folder = Provider->Resolve(hc::git::ToLocator(Src), {}).get();
    QVERIFY(Folder.HasValue());
    hc::archive::PlanRequest Plan;
    Plan.sources_.push_back({Folder.Value(), Provider, {}});
    Plan.destination_ = {S::LocatorKind::Local, QDir(Target).filePath("files.zip").toStdString()};
    Plan.format_ = "zip";
    Plan.composition_.preservePaths_ = true;
    hc::archive::CreationPlanner Planner(std::move(Plan));
    bool Completed = false;
    for (int I = 0; I < 100 && !Completed; ++I) {
        const auto Step = Planner.Advance({});
        if (Step.error_) QFAIL(Step.error_->code_.c_str());
        Completed = Step.next_ == O::JobState::Completed;
    }
    QVERIFY(Completed);
    const auto Outputs = Planner.Take();
    QCOMPARE(Outputs.size(), 1u);
    const auto& Rows = Outputs.front().entries_;
    QVERIFY(std::any_of(Rows.begin(), Rows.end(), [&](const auto& Item) {
        return Item.member_ == Member && Item.source_.entry_.locator_ == hc::git::ToLocator({Repo->Info().id_, First, Member.toUtf8(), false});
    }));
    auto Reader = hc::git::MakeProvider(Repo, Second);
    auto Items = Reader->Resolve(hc::git::ToLocator({Repo->Info().id_, Second, "items", true}), {}).get();
    QVERIFY(Items.HasValue());
    hc::archive::PlanRequest MixedPlan;
    MixedPlan.sources_.push_back({Items.Value(), Reader, {}});
    MixedPlan.destination_ = {S::LocatorKind::Local, QDir(Target).filePath("mixed.zip").toStdString()};
    MixedPlan.format_ = "zip";
    MixedPlan.composition_.preservePaths_ = true;
    hc::archive::CreationPlanner MixedPlanner(std::move(MixedPlan));
    int MixedSkipped = 0;
    bool MixedReady = false;
    QString MixedError;
    for (int Step = 0; Step < 100 && !MixedReady; ++Step) {
        const auto Next = MixedPlanner.Advance({});
        for (const auto& Item : Next.items_) if (Item.error_ && Item.status_ == O::ItemOutcome::Status::Skipped) ++MixedSkipped;
        if (Next.error_) { MixedError = QString::fromStdString(Next.error_->code_); break; }
        MixedReady = Next.next_ == O::JobState::Completed;
    }
    O::FileOperationRequest Request;
    Request.sources_.push_back({Items.Value(), Reader, {}});
    Request.destination_ = {S::LocatorKind::Local, QDir::toNativeSeparators(Target).toStdString()};
    Request.destinationWriter_ = S::MakeNativeWritableStorage(S::LocatorKind::Local, S::MakeNativeReadProvider(S::LocatorKind::Local));
    auto* Jobs = TyStCommandMgr::GetInstance()->Bridge()->FileJobs();
    auto Job = Jobs->Submit(std::move(Request), {}, false, true, false, false);
    if (!Job.HasValue()) QFAIL(Job.Failure().code_.c_str());
    const auto& Future = Job.Value().completion_;
    QTRY_VERIFY_WITH_TIMEOUT(Future.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready, 30000);
    const auto& Result = Future.get();
    if (Result.snapshot_.error_) QFAIL(Result.snapshot_.error_->code_.c_str());
    QCOMPARE(Result.snapshot_.state_, O::JobState::Completed);
    QCOMPARE(Result.snapshot_.skippedItems_, 2u);
    for (const auto* Code : {"windows-name-invalid", "git.submodule"})
        QVERIFY(std::any_of(Result.items_.begin(), Result.items_.end(), [Code](const auto& Item) {
            return Item.status_ == O::ItemOutcome::Status::Skipped && Item.error_ && Item.error_->code_ == Code;
        }));
    QPointer<QDialog> Report;
    QTRY_VERIFY_WITH_TIMEOUT((Report = main_->findChild<QDialog*>("hc.git.copyResult")), 10000);
    auto* Skipped = Report->findChild<QTableWidget*>("hc.git.skipped");
    QVERIFY(Skipped);
    QCOMPARE(Skipped->rowCount(), 2);
    QVERIFY(!Skipped->findItems("aux.md", Qt::MatchContains).isEmpty());
    const auto Images = qEnvironmentVariable("HC_GIT_PANEL_IMAGES");
    if (!Images.isEmpty()) {
        const auto Theme = fm::style::ThemeManager::instance().scheme();
        auto* Colors = TyStColorSchemeMgr::GetInstance();
        const auto Original = Colors->Current();
        const auto Restore = qScopeGuard([&] {
            fm::style::ThemeManager::instance().setScheme(Theme);
            emit Colors->sigColorSchemeChanged(Original);
        });
        main_->showNormal();
        main_->resize(1920, 1000);
        Report->move(main_->mapToGlobal(QPoint(40, 48)));
        for (const bool Dark : {false, true}) {
            fm::style::ThemeManager::instance().setScheme(Dark ? fm::style::ThemeManager::Scheme::Dark : fm::style::ThemeManager::Scheme::Light);
            emit Colors->sigColorSchemeChanged(Colors->ForMode(Dark));
            QTest::qWait(300);
            auto Picture = main_->grab();
            QPainter Painter(&Picture);
            Painter.drawPixmap(main_->mapFromGlobal(Report->mapToGlobal(QPoint())), Report->grab());
            Painter.end();
            QVERIFY(Picture.save(QDir(Images).filePath(Dark ? "panel-copy-result-dark.png" : "panel-copy-result-light.png")));
        }
    }
    Report->close();
    QFile Copied(QDir(Target).filePath("items/valid.txt"));
    QVERIFY(Copied.open(QIODevice::ReadOnly));
    QCOMPARE(Copied.readAll(), Contents);
    QCOMPARE(Git({"rev-parse", "HEAD"}), First);
    QVERIFY2(MixedReady, qPrintable(MixedError));
    QCOMPARE(MixedSkipped, 2);
    const auto Safe = MixedPlanner.Take();
    QVERIFY(!Safe.empty());
    for (const auto& Item : Safe.front().entries_) QVERIFY(!Item.member_.endsWith("aux.md") && !Item.member_.endsWith("module"));
    QTRY_VERIFY_WITH_TIMEOUT(!Report, 3000);
    // 계획만 통과한 뒤 생성 단계에서 실패하거나 건너뜀 사유를 잃어버리지 않는지도 본다.
    auto* Panel = panels_.front();
    auto* Peer = panels_.back();
    const auto Close = qScopeGuard([&] {
        for (auto* Window : main_->findChildren<QDialog*>("hc.git.copyResult")) Window->close();
        Panel->ChangeCurrentPath(unc_, {});
        Peer->ChangeCurrentPath(unc_, {});
        QTest::qWait(150);
    });
    const auto At = hc::git::Address({Repo->Info().id_, Second, {}, true});
    Panel->ChangeCurrentPath(At, {});
    Peer->ChangeCurrentPath(Target, {});
    QTRY_VERIFY_WITH_TIMEOUT(Panel->CurrentPath() == At && model(Panel)->property("hc.git.values").toHash().contains("done") &&
        !model(Peer)->IsLoading() && QDir::fromNativeSeparators(Peer->CurrentPath()) == Target, 12000);
    const auto Zip = QDir(Target).filePath("mixed.zip");
    bool Requested = false;
    int Attempts = 0;
    QTimer Submit;
    connect(&Submit, &QTimer::timeout, main_, [&] {
        auto* Window = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!Window || Window->objectName() != "hc.archive.create") return;
        auto* Queue = Window->findChild<QPushButton*>("hc.archive.create.queue");
        if (++Attempts == 1) {
            Window->findChild<QComboBox*>("hc.archive.create.format")->setCurrentIndex(1);
            Window->findChild<QLineEdit*>("hc.archive.create.path")->setText(Target);
            Window->findChild<QLineEdit*>("hc.archive.create.filename")->setText("mixed.zip");
            Window->findChild<QCheckBox*>("hc.archive.create.encrypt")->setChecked(false);
            return;
        }
        if (Attempts > 90) { Window->reject(); return; }
        if (Queue && Queue->isEnabled()) { Requested = true; Queue->click(); }
    });
    Submit.start(80);
    QVERIFY(Panel->Git()->Execute("hc.git.archiveCommit"));
    QTRY_VERIFY_WITH_TIMEOUT(Requested, 10000);
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(Zip), 18000);
    QFile File(Zip);
    QVERIFY(File.open(QIODevice::ReadOnly));
    const auto Archive = File.readAll();
    QVERIFY(Archive.startsWith("PK") && Archive.contains("valid.txt") && !Archive.contains("aux.md") && !Archive.contains("module"));
    QTRY_VERIFY_WITH_TIMEOUT((Report = main_->findChild<QDialog*>("hc.git.copyResult")), 6000);
    auto* Reasons = Report->findChild<QTableWidget*>("hc.git.skipped");
    QVERIFY(Reasons && Reasons->rowCount() == 2);
    QCOMPARE(Git({"rev-parse", "HEAD"}), First);
}

// 기능 시험과 분리해 같은 커밋 · 같은 목록으로 양쪽 테마의 실제 위젯을 기록한다.
void captureGitPanelBoards()
{
    const auto Images = qEnvironmentVariable("HC_GIT_PANEL_IMAGES");
    if (Images.isEmpty()) QSKIP("HC_GIT_PANEL_IMAGES");
    QVERIFY(localOnly_);
    QVERIFY(QDir().mkpath(Images));
    const QDir Output(Images);
    QFile Geometry(Output.filePath("panel-metrics.tsv"));
    QVERIFY(Geometry.open(QIODevice::WriteOnly | QIODevice::Truncate));
    auto* Colors = TyStColorSchemeMgr::GetInstance();
    const auto Original = Colors->Current();
    const auto Theme = fm::style::ThemeManager::instance().scheme();
    const auto Font = qApp->font();
    const auto Restore = qScopeGuard([&] {
        qApp->setFont(Font);
        fm::style::ThemeManager::instance().setScheme(Theme);
        emit Colors->sigColorSchemeChanged(Original);
    });
    auto Product = Font;
    Product.setPixelSize(15);
    qApp->setFont(Product);
    auto Scheme = Original;
    Scheme.FileList_Font = QFont("D2Coding ligature");
    Scheme.FileList_Font.setPixelSize(21);
    Scheme.IsInverseCursor = Scheme.IsInverseSelect = false;
    main_->showNormal();
    main_->resize(1920, 1000);
    auto* Left = main_->findChild<CmpPanel*>("cmpLeftPanel");
    auto* Right = main_->findChild<CmpPanel*>("cmpRightPanel");
    QVERIFY(Left && Right);
    QStringList Differences;
    const auto Capture = [&](const QString& Name, QWidget* Popup = nullptr, QMenu* Parent = nullptr) {
        for (const bool Dark : {false, true}) {
            fm::style::ThemeManager::instance().setScheme(Dark ? fm::style::ThemeManager::Scheme::Dark : fm::style::ThemeManager::Scheme::Light);
            const auto List = Scheme.FileList_Font;
            Scheme = Colors->ForMode(Dark);
            Scheme.FileList_Font = List;
            Scheme.IsInverseCursor = Scheme.IsInverseSelect = false;
            emit Colors->sigColorSchemeChanged(Scheme);
            QTest::qWait(350);
            const auto Key = "panel-" + Name + (Dark ? "-dark" : "-light");
            auto Picture = main_->grab();
            if (Popup) {
                if (!Popup->isVisible()) return false;
                QPainter Painter(&Picture);
                if (Parent && Parent->isVisible())
                    Painter.drawPixmap(main_->mapFromGlobal(Parent->mapToGlobal(QPoint())), Parent->grab());
                Painter.drawPixmap(main_->mapFromGlobal(Popup->mapToGlobal(QPoint())), Popup->grab());
            }
            if (Picture.size() != QSize(1920, 1000) || !Picture.save(Output.filePath(Key + ".png"))) return false;
            for (auto* Widget : main_->findChildren<QWidget*>()) {
                const auto Id = Widget->objectName();
                if (!Widget->isVisible() || (!Id.startsWith("hc.git.") && Id != "hc.panelTabs" && Id != "hc.panelPathRow")) continue;
                const auto Pos = Widget->mapTo(main_, QPoint());
                const auto Color = Widget->palette().color(Widget->foregroundRole());
                const auto Row = QString("%1\t%2\t%3\t%4\t%5\t%6\t%7\t%8\t%9\n")
                    .arg(Key, Id).arg(Pos.x()).arg(Pos.y()).arg(Widget->width()).arg(Widget->height())
                    .arg(QFontInfo(Widget->font()).pixelSize()).arg(Color.name(), QFontInfo(Widget->font()).family());
                Geometry.write(Row.toUtf8());
            }
            if (Name == "commit") {
                const auto Check = [&](bool Good, const QString& Item) {
                    if (!Good) Differences.append(Key + " " + Item);
                };
                const auto Place = [&](CmpPanel* Side, const QString& Id) {
                    auto* Control = Side->findChild<QWidget*>(Id);
                    if (!Control || !Control->isVisible()) return QRect();
                    return QRect(Control->mapTo(main_, QPoint()), Control->size());
                };
                const auto Close = [](int Actual, int Expected) { return qAbs(Actual - Expected) <= 2; };
                const auto Band = Place(Left, "hc.git.band");
                const auto Badge = Place(Left, "hc.git.readOnly");
                const auto Branch = Place(Right, "hc.git.branch");
                const auto Repo = Place(Left, "hc.git.repository");
                const auto Path = Place(Left, "hc.panelPath");
                const auto Status = Place(Left, "hc.panelStatus");
                Check(Close(Band.x(), 9) && Close(Band.y(), 185) && Band.height() == 32, "band");
                Check(Close(Badge.x(), 17) && Close(Badge.y(), 194) && Close(Badge.width(), 68) && Badge.height() == 16, "badge");
                Check(Close(Repo.x(), 17) && Close(Repo.y(), 117) && Repo.height() == 24, "repository");
                Check(Close(Path.x(), 17) && Close(Path.y(), 149) && Path.height() == 24, "path");
                Check(Branch.height() == 24 && Close(Branch.y(), 149) && Branch.width() >= 70, "branch");
                Check(Close(Status.y(), 864) && Close(Status.height(), 24), "status");
                auto* Bar = Left->findChild<QWidget*>("hc.panelStatus");
                Check(Bar && Bar->property("leftText").toString().contains("2 / 15"), "selection");
                Check(Bar && Bar->property("rightText").toString().contains(tr("커밋 폴더")), "profile");
                Check(!main_->windowTitle().contains("git:") && main_->windowTitle().contains("src @ v1.4.0"), "title");
                for (const auto* Id : {"hc.git.changedOnly", "hc.git.open", "hc.git.more"}) {
                    auto* Control = Left->findChild<QWidget*>(Id);
                    Check(Control && Control->height() == 24 && QFontInfo(Control->font()).pixelSize() == 12, Id);
                }
                const auto Pixels = Picture.toImage();
                const auto ColorCheck = [&](QRect Box, const QString& Hex, const QString& Name, int Tolerance) {
                    const QColor Target(Hex);
                    int Best = 766;
                    Box = Box.intersected(Pixels.rect());
                    for (int X = Box.left(); X <= Box.right(); ++X) for (int Y = Box.top(); Y <= Box.bottom(); ++Y) {
                        const auto Color = Pixels.pixelColor(X, Y);
                        Best = qMin(Best, qAbs(Target.red() - Color.red()) + qAbs(Target.green() - Color.green()) + qAbs(Target.blue() - Color.blue()));
                    }
                    Geometry.write(QString("%1\t%2\t%3\t%4\n").arg(Key, Name, Hex).arg(Best).toUtf8());
                    Check(Best <= Tolerance, Name + " " + QString::number(Best));
                };
                ColorCheck(Badge, Dark ? "#2a3a55" : "#dce6f7", "badge-color", 12);
                ColorCheck(Band, Dark ? "#2b2b27" : "#ecebe3", "band-color", 12);
                ColorCheck({633, 284, 137, 32}, Dark ? "#c2c2b8" : "#45443b", "same", 24);
                ColorCheck({633, 344, 137, 32}, Dark ? "#ecece6" : "#17170f", "changed", 24);
                ColorCheck({633, 617, 137, 29}, Dark ? "#f2766b" : "#b8231a", "missing", 24);
                // 실제 선택한 둘째 줄의 바탕과 글자 픽셀 사이 명암비를 반전 설정별로 잰다.
                auto* ListView = qobject_cast<CGridView*>(Left->GetFocusView(Left->CurrentTabIndex()));
                if (!ListView) return false;
                const auto Contrast = [&](const QImage& Image, const QString& Style, bool Inverse) {
                    QRect Cell(652, 526, 120, 30);
                    if (auto* Widget = ListView->findChild<Qtitan::Grid*>()) {
                        for (const auto& Hit : Widget->hitInfoAll()) {
                            if (Hit.info() != Qtitan::GridHitInfo::Cell || Hit.columnIndex() != 2) continue;
                            const QRect Box(Widget->viewport()->mapTo(main_, Hit.rect().topLeft()), Hit.rect().size());
                            if (Box.top() <= 541 && Box.bottom() >= 541) { Cell = Box; break; }
                        }
                    }
                    const auto Background = Image.pixelColor(Cell.right() - 4, Cell.center().y());
                    double Best = 1;
                    QColor Ink;
                    for (int Y = Cell.center().y() - 9; Y <= Cell.center().y() + 9; ++Y) for (int X = Cell.left() + 4; X <= Cell.right() - 4; ++X) {
                        const auto Color = Image.pixelColor(X,Y);
                        const auto Ratio = fm::style::contrastRatio(Background, Color);
                        if (Ratio > Best) { Best = Ratio; Ink = Color; }
                    }
                    Geometry.write(QString("%1\tcontrast-%2-%3\t%4\t%5\t%6\n").arg(Key, Style).arg(Inverse).arg(Background.name(), Ink.name()).arg(Best).toUtf8());
                    Check(ListView->ListAppearance().invertSelection == Inverse, Style + " selection mode");
                    Check(Best >= 4.5, QString("%1 selection contrast %2 %3").arg(Style).arg(Inverse).arg(Best));
                    if (Style == "standard" && !Inverse)
                        Check(Ink.red() > Ink.green() + 50 && Ink.red() > Ink.blue() + 50, "selection red");
                };
                Contrast(Pixels, "product", false);
                Scheme.IsInverseSelect = true;
                ListView->ApplyColorScheme(Scheme);
                QTest::qWait(100);
                Contrast(main_->grab().toImage(), "product", true);
                // Paper Fluent에서 두 설정 모두 강조색으로 채우므로 옅은 선택색은 표준 테마로 따로 확인한다.
                fm::style::ThemeScope::set(ListView, fm::style::ThemeColors(Dark ? fm::style::Variant::Dark :
                    fm::style::Variant::Light, fm::style::Design::Standard), false);
                for (bool Inverse : {true, false}) {
                    Scheme.IsInverseSelect = Inverse;
                    ListView->ApplyColorScheme(Scheme);
                    QTest::qWait(100);
                    Contrast(main_->grab().toImage(), "standard", Inverse);
                }
                fm::style::ThemeScope::clear(ListView);
                ListView->ApplyColorScheme(Scheme);
                QTest::qWait(100);
            }
            Geometry.flush();
        }
        return true;
    };
    QTemporaryDir Root;
    QVERIFY(Root.isValid());
    const auto Repo = Root.filePath("PhotoNote");
    QVERIFY(QDir().mkpath(Repo));
    const auto Path = [&](const QString& Name) { return QDir(Repo).filePath(Name); };
    hc::test::RunGit(Repo, {"init", "-q"});
    const QStringList Names{"app.cpp", "app.hpp", "cache.cpp", "cache.hpp", "gridView.cpp", "infoPanel.cpp", "infoPanel.hpp",
        "legacy.cpp", "legacy.hpp", "main.cpp", "settingsPage.cpp", "strings.rc", "tileView.hpp", "view.cpp", "view.hpp"};
    const QList<int> Bytes{9646, 2150, 8069, 2007, 18749, 12360, 1782, 22426, 2765, 1178, 16036, 3092, 2499, 29880, 2417};
    // 커밋 번호만 Git이 실제로 만든 것을 쓴다. 각 파일의 마지막 변경 날짜와 크기는 시안의 값이다.
    const auto Record = [&](const QByteArray& When, const QString& Subject) {
        qputenv("GIT_AUTHOR_DATE", "2026-" + When + ":00+09:00");
        qputenv("GIT_COMMITTER_DATE", "2026-" + When + ":00+09:00");
        const auto Reset = qScopeGuard([] { qunsetenv("GIT_AUTHOR_DATE"); qunsetenv("GIT_COMMITTER_DATE"); });
        hc::test::RunGit(Repo, {"add", "-A"});
        hc::test::RunGit(Repo, {"commit", "--allow-empty", "-q", "--author", tr("김하늘 <author@example.invalid>"), "-m", Subject});
        return hc::test::RunGit(Repo, {"rev-parse", "HEAD"}).trimmed();
    };
    const auto Write = [&](int I, int Delta) {
        if (Names[I] == "view.cpp") {
            // 한 줄짜리 채움 데이터 대신 미리 보기에서 변경 구간과 문맥을 구별할 수 있는 예제를 쓴다.
            QByteArray Data = "#include \"view.hpp\"\n#include \"cache.hpp\"\n\n"
                "void View::openPhoto(const QString& path)\n{\n"
                "    if (path.isEmpty())\n        return;\n\n";
            if (Delta > 0) Data += "    const auto photo = cache_.load(path);\n"
                "    if (photo.isNull()) {\n        showError(path);\n        return;\n    }\n"
                "    setPhoto(photo);\n    refreshDetails();\n";
            else Data += "    setPhoto(QImage(path));\n";
            Data += "    update();\n}\n\nvoid View::resizeEvent(QResizeEvent* event)\n{\n"
                "    QWidget::resizeEvent(event);\n";
            Data += Delta > 0 ? "    fitPhoto(event->size());\n    updateOverlay();\n" : "    fitPhoto(size());\n";
            Data += "}\n\n";
            const int Size = Bytes[I] + Delta;
            const QByteArray Sample = "// preview sample\n";
            Data += Sample.repeated((Size - Data.size()) / Sample.size());
            Data += QByteArray(Size - Data.size(), ' ');
            hc::test::WriteFile(Path("src/" + Names[I]), Data);
            return;
        }
        const auto Prefix = Names[I].toUtf8() + '\n';
        hc::test::WriteFile(Path("src/" + Names[I]), Prefix + QByteArray(Bytes[I] - Prefix.size() + Delta, char('a' + I + (Delta > 0))));
    };
    const auto Group = [&](const QByteArray& Date, QList<int> Files, const QString& Title) {
        for (const auto I : Files) Write(I, 0);
        Record(Date, Title);
    };
    Group("06-02T13:50", {9}, tr("사진 메모를 시작한다"));
    Group("08-14T09:12", {7, 8}, tr("이전 파일을 읽는다"));
    Group("10-30T17:44", {11}, tr("메뉴 이름을 고친다"));
    Group("11-28T16:40", {1}, tr("창의 크기를 기억한다"));
    for (const auto I : {0, 2, 3, 4, 10, 12, 13, 14}) Write(I, -230);
    hc::test::WriteFile(Path("docs/images/preview.bin"), QByteArray(3 * 1024 * 1024, 'x'));
    const auto Base = Record("11-28T17:05", tr("v1.3.2 버전을 확정한다"));
    Group("12-05T10:21", {0}, tr("시작 화면을 추가한다"));
    Group("12-16T11:35", {4, 12}, tr("격자 보기를 추가한다"));
    Group("12-17T14:02", {2, 3}, tr("캐시를 비우는 시점을 고친다"));
    Group("12-17T18:26", {5, 6}, tr("사진 정보를 표시한다"));
    Group("12-18T09:57", {13, 14}, tr("사진 보기를 고친다"));
    Group("12-19T15:08", {10}, tr("설정 화면을 정리한다"));
    const auto First = Record("12-20T14:00", tr("v1.4.0 버전을 확정한다"));
    hc::test::RunGit(Repo, {"tag", "v1.4.0"});
    for (const auto I : {2, 3, 4, 10, 13}) Write(I, 230);
    for (const auto& Name : {"legacy.cpp", "legacy.hpp", "strings.rc"}) QVERIFY(QFile::remove(Path("src/" + QString::fromLatin1(Name))));
    QVERIFY(QFile::rename(Path("src/tileView.hpp"), Path("src/gridView.hpp")));
    for (const auto& Name : {"decoder/heicDecoder.cpp", "decoder/heicDecoder.hpp", "decoder/decoder.hpp", "thumbDecoder.cpp"})
        hc::test::WriteFile(Path("src/" + QString::fromLatin1(Name)), QByteArray(1350, 'z'));
    Record("12-26T10:41", tr("사진을 읽는 방법 변경"));
    hc::test::WriteFile(Path("docs/untracked-one"), "one");
    hc::test::WriteFile(Path("docs/untracked-two"), "two");
    auto Found = hc::git::Repository::Open(Repo, hc::defaults::Git(), {});
    QVERIFY(Found.HasValue());
    const auto Id = Found.Value()->Info().id_;
    auto& Registry = hc::git::RepositoryRegistry::Shared();
    Registry.NoteOpened(Id, {Base, "v1.3.2", {}, QDateTime::currentDateTimeUtc()});
    Registry.NoteOpened(Id, {First, "v1.4.0", {}, QDateTime::currentDateTimeUtc()});
    QTRY_VERIFY_WITH_TIMEOUT(Registry.Opened(Id, Base) && Registry.Opened(Id, First), 5000);
    const auto Current = hc::git::Address({Id, First, "src", true});
    const auto Older = hc::git::Address({Id, Base, "src", true});
    const auto Go = [&](CmpPanel* Panel, const QString& Path) {
        Panel->ChangeCurrentPath(Path, {});
        return QTest::qWaitFor([&] {
            auto* M = qobject_cast<CFSModel*>(model(Panel));
            return M && !M->IsLoading() && !M->HasPlaceholder() && M->CanUseSnapshot() &&
                (!hc::git::IsGit(Path) || (Panel->CurrentPath() == Path && M->property("hc.git.values").toHash().contains("done")));
        }, 25000);
    };
    QVERIFY(Go(Right, Path("src")));
    QVERIFY(Go(Left, Current));
    auto* Branch = Right->findChild<QPushButton*>("hc.git.branch");
    QTRY_VERIFY_WITH_TIMEOUT(Branch && Branch->isVisible(), 15000);
    auto* Band = Left->findChild<QWidget*>("hc.git.band");
    QVERIFY(Band && Band->isVisible());
    emit Left->sig_NotifyPanelActivated();
    auto* Grid = qobject_cast<CGridView*>(Left->GetFocusView(Left->CurrentTabIndex()));
    QVERIFY(Grid);
    QStringList Keys;
    for (int Row = 0; Row < model(Left)->rowCount(); ++Row) {
        const auto Item = model(Left)->GetFileInfo(model(Left)->index(Row, 0));
        if (Item && Item->storageEntry_ && (Item->Name_ == "legacy.cpp" || Item->Name_ == "legacy.hpp"))
            Keys.append(hc::workspace::SelectionKey(*Item->storageEntry_));
    }
    QCOMPARE(Keys.size(), 2);
    Grid->RestoreSelection(Keys, Keys.front());
    const auto RestoreTab = Left->CaptureWorkspace();
    QVERIFY(Capture("commit"));
    QVERIFY(Band->height() >= 22 && Band->height() <= 56);
    QVERIFY(Band->width() > 780 && Band->width() < 1110);
    QCOMPARE(QFontInfo(qApp->font()).pixelSize(), 15);
    QCOMPARE(QFontInfo(Scheme.FileList_Font).pixelSize(), 21);
    QVERIFY(Band->palette().color(QPalette::Text) != Band->palette().color(QPalette::Base));
    QVERIFY(main_->SwapPanels());
    QVERIFY(Capture("commit-right"));
    QVERIFY(main_->SwapPanels());
    // 상태별로 실제 단추를 같은 폭과 글꼴의 경로 줄에 놓는다. 네트워크 및 신뢰 화면은 외부 접근 없이 문구만 대입한다.
    const auto OriginalBranch = Branch->text();
    for (const bool Dark : {false, true}) {
        fm::style::ThemeManager::instance().setScheme(Dark ? fm::style::ThemeManager::Scheme::Dark : fm::style::ThemeManager::Scheme::Light);
        QTest::qWait(250);
        const auto& Palette = fm::style::themeColorsFor(Branch);
        QPixmap Board(1920, 1000);
        Board.fill(Palette[fm::style::Token::Alt]);
        QPainter Canvas(&Board);
        const auto Short = hc::git::ShortId(First);
        const QList<QPair<QString, QString>> Labels{
            {OriginalBranch, {}}, {Short, tr("브랜치 없음")}, {"main", tr("첫 커밋 전")}, {"main", tr("병합 중")},
            {"feature/decoder", tr("리베이스 3 / 5")}, {"main", tr("확인 중…")}, {tr("Git 신뢰 확인"), {}},
            {"third_party/exif", Short}, {tr("Git 상태 읽기"), {}}, {tr("Git 준비"), {}}};
        int Y = 80;
        const auto SetChip = [&](const QString& Title, const QString& Detail) {
            Branch->setProperty("trust", Title == tr("Git 신뢰 확인"));
            Branch->setProperty("setup", Title == tr("Git 신뢰 확인") || Title == tr("Git 준비"));
            Branch->setProperty("read", Title == tr("Git 상태 읽기"));
            Branch->setProperty("detail", Detail);
            Branch->setText(Title);
            Branch->updateGeometry();
            Branch->update();
            QTest::qWait(60);
        };
        for (const auto& [Title, Detail] : Labels) {
            SetChip(Title, Detail);
            const auto Row = Right->findChild<QWidget*>("hc.panelPathRow")->grab();
            Canvas.drawPixmap(430, Y, Row);
            Y += 86;
        }
        Canvas.end();
        QVERIFY(Board.save(Output.filePath(Dark ? "panel-chip-dark.png" : "panel-chip-light.png")));
        SetChip(OriginalBranch, {});
    }
    const auto CaptureChild = [&](const QString& Name, QMenu* Parent, QMenu* Child) {
        if (!Parent || !Child) return false;
        Parent->setActiveAction(Child->menuAction());
        const auto Rect = Parent->actionGeometry(Child->menuAction());
        if (!Child->isVisible()) Child->popup(Parent->mapToGlobal(Rect.topRight()));
        const auto Taken = Capture(Name, Child, Parent);
        Child->close();
        return Taken;
    };
    auto* LocalGrid = qobject_cast<CGridView*>(Right->GetFocusView(Right->CurrentTabIndex()));
    QVERIFY(LocalGrid);
    emit Right->sig_NotifyPanelActivated();
    for (int Row = 0; Row < model(Right)->rowCount(); ++Row) {
        const auto Item = model(Right)->GetFileInfo(model(Right)->index(Row, 0));
        if (Item && Item->storageEntry_ && Item->Name_ == "view.cpp") {
            LocalGrid->RestoreSelection({}, hc::workspace::SelectionKey(*Item->storageEntry_));
            break;
        }
    }
    bool LocalCapture = false;
    {
        ContextMenuProbe Probe([&](QMenu* Main) -> QAction* {
            auto* Sub = Main->findChild<QMenu*>("hc.git.localFileMenu");
            LocalCapture = CaptureChild("menu-local-file", Main, Sub);
            return nullptr;
        });
        TyStCommandMgr::GetInstance()->Bridge()->ExecFileContextMenu(LocalGrid, LocalGrid->CursorIndexForMenu(),
            false, main_->mapToGlobal(QPoint(1012, 192)), true);
    }
    if (!LocalCapture) Differences.append("local-file menu");
    if (auto* Commands = main_->findChild<QMenu*>("hc.userMenu.git")) {
        auto* Parent = qobject_cast<QMenu*>(Commands->parentWidget());
        if (!Parent) for (auto* Candidate : main_->findChildren<QMenu*>())
            if (Candidate->actions().contains(Commands->menuAction())) { Parent = Candidate; break; }
        if (Parent) {
            Parent->popup(main_->mapToGlobal(QPoint(338, 72)));
            QTest::qWait(180);
            if (!CaptureChild("menu-command", Parent, Commands)) Differences.append("command submenu");
            Parent->close();
        } else Differences.append("command parent");
    } else Differences.append("command menu");
    auto* Drive = Left->findChild<QPushButton*>("hc.panelDrive");
    if (Drive && Drive->menu()) {
        Drive->menu()->popup(main_->mapToGlobal(QPoint(16, 142)));
        QVERIFY(Capture("menu-location", Drive->menu()));
        Drive->menu()->close();
    } else Differences.append("drive menu");
    emit Left->sig_NotifyPanelActivated();
    if (auto* More = Left->findChild<QPushButton*>("hc.git.more")) More->click();
    if (auto* Menu = Left->findChild<QMenu*>("hc.git.moreMenu")) {
        QVERIFY(Capture("menu-more", Menu));
        auto* Web = Menu->findChild<QAction*>("hc.git.webPage");
        QVERIFY(Web && !Web->isEnabled());
        Menu->close();
    } else Differences.append("more menu");
    Branch->click();
    auto* BranchMenu = Right->findChild<QMenu*>("hc.git.branchMenu");
    QVERIFY(BranchMenu && Capture("menu-local", BranchMenu));
    auto* Web = BranchMenu->findChild<QAction*>("hc.git.webPage");
    QVERIFY(Web && !Web->isEnabled());
    BranchMenu->close();
    emit Left->sig_NotifyPanelActivated();
    for (int Row = 0; Row < model(Left)->rowCount(); ++Row) {
        const auto Item = model(Left)->GetFileInfo(model(Left)->index(Row, 0));
        if (Item && Item->storageEntry_ && Item->Name_ == "view.cpp") {
            Grid->RestoreSelection({}, hc::workspace::SelectionKey(*Item->storageEntry_));
            break;
        }
    }
    QMenu Menu(Left);
    QVERIFY(Left->Git()->ContextMenu(&Menu, Grid->CursorIndexForMenu()));
    Menu.popup(Left->mapToGlobal(QPoint(65, 154)));
    QVERIFY(Capture("menu-commit", &Menu));
    Menu.close();
    Grid->RestoreSelection(Keys, Keys.front());
    hc::ui::FileOperationDialogRequest Input;
    Input.command_ = "hc.file.copy";
    Input.source_ = Current;
    Input.sourceText_ = tr("커밋 v1.4.0 (%1)에서 꺼내기 · PhotoNote\\src").arg(hc::git::ShortId(First));
    Input.names_ = {"legacy.cpp", "legacy.hpp"};
    for (const auto& Name : std::as_const(Input.names_)) {
        for (int Row = 0; Row < model(Left)->rowCount(); ++Row) {
            const auto At = model(Left)->index(Row, 0);
            const auto Item = model(Left)->GetFileInfo(At);
            if (!Item || !Item->storageEntry_ || Item->Name_ != Name) continue;
            const auto Icon = At.data(Qt::DecorationRole);
            Input.icons_.append(Icon.typeId() == QMetaType::QIcon ? Icon.value<QIcon>() : QIcon(Icon.value<QPixmap>()));
            Input.sizes_.append(QLocale().formattedDataSize(qint64(Item->storageEntry_->size_), 2));
            break;
        }
    }
    Input.initialValue_ = Root.filePath("out");
    Input.nativeDestination_ = true;
    hc::ui::FileOperationDialog Dialog(Input, main_);
    Dialog.show();
    Dialog.move(main_->mapToGlobal(QPoint(40, 48)));
    QVERIFY(Capture("copy", &Dialog));
    QVERIFY(Dialog.findChild<QComboBox*>("hc.git.date")->isVisible());
    QVERIFY(Dialog.findChild<QRadioButton*>("hc.git.filtered")->isVisible());
    Dialog.reject();
    // 속도 제한으로 복사 진행 중의 화면을 잡고 같은 작업을 멈췄다가 이어서 끝낸다.
    namespace O = hc::operations;
    namespace S = hc::storage;
    auto* Jobs = TyStCommandMgr::GetInstance()->Bridge()->FileJobs();
    auto Provider = hc::git::MakeProvider(Found.Value(), Base);
    const auto Source = Provider->Resolve(hc::git::ToLocator({Id, Base, "docs", true}), {}).get();
    QVERIFY(Source.HasValue());
    const auto Submit = [&](const QString& To) {
        O::FileOperationRequest Request;
        Request.sources_.push_back({Source.Value(), Provider, {}});
        Request.destination_ = {S::LocatorKind::Local, QDir::toNativeSeparators(To).toStdString()};
        Request.destinationWriter_ = S::MakeNativeWritableStorage(S::LocatorKind::Local, S::MakeNativeReadProvider(S::LocatorKind::Local));
        Request.bytesPerSecondLimit_ = 512 * 1024;
        return Jobs->Submit(std::move(Request), {}, false, false, true, false);
    };
    const auto Out = Root.filePath("out");
    QVERIFY(QDir().mkpath(Out));
    auto Job = Submit(Out);
    QVERIFY(Job.HasValue());
    const auto JobId = Job.Value().id_;
    auto& Scheduler = Jobs->Scheduler();
    const auto Cleanup = qScopeGuard([&] {
        if (Jobs->IsUiPending(JobId)) (void)Scheduler.Cancel(JobId);
    });
    auto* Progress = main_->findChild<QDialog*>("hc.fileJobs");
    QTRY_VERIFY_WITH_TIMEOUT(Progress && Progress->isVisible(), 5000);
    Progress->move(main_->mapToGlobal(QPoint(40, 48)));
    QTRY_COMPARE_WITH_TIMEOUT(Scheduler.Snapshot(JobId).Value().state_, O::JobState::Running, 10000);
    QVERIFY(Capture("copy-progress", Progress));
    QVERIFY(Scheduler.Pause(JobId, true).HasValue());
    QTRY_COMPARE_WITH_TIMEOUT(Scheduler.Snapshot(JobId).Value().state_, O::JobState::Paused, 10000);
    QVERIFY(Scheduler.Pause(JobId, false).HasValue());
    QTRY_VERIFY_WITH_TIMEOUT(!Jobs->IsUiPending(JobId), 30000);
    QCOMPARE(Job.Value().completion_.get().snapshot_.state_, O::JobState::Completed);
    QCOMPARE(QFileInfo(QDir(Out).filePath("docs/images/preview.bin")).size(), 3 * 1024 * 1024);
    const auto Cancelled = Root.filePath("cancel");
    QVERIFY(QDir().mkpath(Cancelled));
    auto Stop = Submit(Cancelled);
    QVERIFY(Stop.HasValue());
    QVERIFY(Scheduler.Cancel(Stop.Value().id_).HasValue());
    QTRY_VERIFY_WITH_TIMEOUT(!Jobs->IsUiPending(Stop.Value().id_), 15000);
    QCOMPARE(Stop.Value().completion_.get().snapshot_.state_, O::JobState::Cancelled);
    Progress->hide();
    QVERIFY(Left->Git()->Execute("hc.git.changedOnly"));
    QTRY_VERIFY_WITH_TIMEOUT(!model(Left)->IsLoading() && Grid->ColumnProfile().columns_.front().title_ == tr("경로"), 20000);
    QVERIFY(Capture("changed"));
    if (!Grid->GroupingActive() || Grid->BaseView()->modelController()->groupRows().size() != 4)
        Differences.append(tr("변경 그룹 4개"));
    for (int Row = 0; Row < model(Left)->rowCount(); ++Row) {
        const auto At = model(Left)->index(Row, 0);
        const auto Item = model(Left)->GetFileInfo(At);
        if (!Item || Item->Name_ != "view.cpp" || !Item->storageEntry_) continue;
        Grid->RestoreSelection({}, hc::workspace::SelectionKey(*Item->storageEntry_));
        emit Left->sig_NotifyPanelActivated();
        const bool Opened = Left->Git()->Execute("hc.viewer.quick", Grid->ViewIndex(At));
        if (Opened && QTest::qWaitFor([&] { return Right->findChild<hc::git::ui::DiffView*>(); }, 3500)) {
            QTest::qWait(1400);
            QVERIFY(Capture("changed-diff"));
            Left->Git()->Execute("hc.viewer.close");
        } else Differences.append("changed-diff");
        break;
    }
    QVERIFY(Go(Left, Older));
    QVERIFY(Go(Right, Current));
    QTRY_VERIFY_WITH_TIMEOUT(!Left->findChild<QPushButton*>("hc.git.link")->isHidden(), 15000);
    emit Left->sig_NotifyPanelActivated();
    QTest::qWait(750);
    if (!Left->Git()->TwoCommits() || !Left->findChild<QPushButton*>("hc.git.link")->isChecked()) Differences.append("paired navigation");
    if (TyStCommandMgr::GetInstance()->Bridge()->Action("hc.file.copy")->isEnabled()) Differences.append("paired copy");
    QVERIFY(Capture("two"));
    QVERIFY(Left->Git()->Execute("hc.git.menu"));
    auto* LinkedMenu = Left->findChild<QMenu*>("hc.git.moreMenu");
    QVERIFY(LinkedMenu && Capture("menu-more-linked", LinkedMenu));
    LinkedMenu->close();
    QVERIFY(Go(Left, Path("src")));
    QVERIFY(Go(Right, Path("src")));
    QVERIFY(Left->Git()->Execute("hc.git.history"));
    QTRY_VERIFY_WITH_TIMEOUT(GitPanel::Page(Right->GetFocusView(Right->CurrentTabIndex())), 15000);
    QTest::qWait(1200);
    emit Right->sig_NotifyPanelActivated();
    QVERIFY(Capture("history"));
    if (!main_->windowTitle().contains("Git · PhotoNote")) Differences.append(tr("이력 탭 제목"));
    Right->CloseTab();
    const auto Missing = Root.filePath("missing/PhotoNote");
    QVERIFY(Registry.Move(Id, Missing, Missing + "/.git"));
    Left->RestoreWorkspace(RestoreTab);
    emit Left->sig_NotifyPanelActivated();
    QTRY_VERIFY_WITH_TIMEOUT(Left->findChild<QPushButton*>("hc.git.relocate")->isVisible(), 12000);
    QVERIFY(Capture("restore"));
    if (!Left->PlaceText().contains("src @ v1.4.0") || !Left->findChild<QLabel*>("hc.git.summary")->text().contains("PhotoNote"))
        Differences.append(tr("이전 저장소 이름과 커밋 표시"));
    QVERIFY(Go(Right, unc_));
    QVERIFY(Go(Left, unc_));
    QVERIFY2(Differences.isEmpty(), qPrintable(Differences.join("; ")));
}

// 실제 설정 창에서 저장 실패를 일으켜 확인 단추가 성공처럼 닫히지 않는지 확인한다.
void exerciseGitSettings()
{
    QVERIFY(localOnly_);
    QTemporaryDir Temporary;
    QVERIFY(Temporary.isValid());
    auto& Registry = hc::git::RepositoryRegistry::Shared();
    const auto Existing = Temporary.filePath("known");
    const auto Added = Temporary.filePath("new");
    QVERIFY(QDir().mkpath(Existing) && QDir().mkpath(Added));
    QVERIFY(Registry.Trust(Existing));
    const auto Restore = qScopeGuard([&] {
        (void)Registry.Distrust(Existing);
        (void)Registry.Distrust(Added);
    });
    QMainOpts Dialog(main_);
    Dialog.show();
    QTest::qWait(80);
    Dialog.LoadSettings();
    auto* List = Dialog.findChild<QTreeWidget*>("hc.settings.git.trusted");
    auto* Ok = Dialog.findChild<QPushButton*>("btnOK");
    auto* Status = Dialog.findChild<QLabel*>("hc.settings.saveStatus");
    QVERIFY(List && Ok && Status);
    QTRY_VERIFY_WITH_TIMEOUT(!List->findItems(QDir::toNativeSeparators(Existing), Qt::MatchExactly).isEmpty(), 10000);
    auto* Pending = new QTreeWidgetItem(List, {QDir::toNativeSeparators(Added)});
    Pending->setData(0, Qt::UserRole, Added);
    const auto File = QDir::toNativeSeparators(hc::defaults::GitRepositoriesFile(hc::settings::Paths().directory_));
    const auto Handle = CreateFileW(qUtf16Printable(File), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    QVERIFY(Handle != INVALID_HANDLE_VALUE);
    QStringList Warnings;
    {
        const auto Unlock = qScopeGuard([Handle] { CloseHandle(Handle); });
        QTimer Answers;
        connect(&Answers, &QTimer::timeout, &Dialog, [&] {
            auto* Window = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!Window || Window == &Dialog) return;
            if (auto* Box = qobject_cast<QMessageBox*>(Window)) Warnings.append(Box->text());
            Window->accept();
        });
        Answers.start(20);
        Ok->click();
        QVERIFY(Dialog.isVisible());
        QVERIFY(Status->text().contains(tr("신뢰 목록을 저장하지 못했습니다")));
        QVERIFY(!Warnings.isEmpty());
        QVERIFY(!Registry.IsTrusted(Added));
    }
    Ok->click();
    QVERIFY(!Dialog.isVisible());
    QVERIFY(Registry.IsTrusted(Added));
}
