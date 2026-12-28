/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

// 커밋 폴더와 이력 화면도 다른 폴더, 도구와 같은 탭 관리를 받는지 본다. 어느 목록에도 내부 주소를 보이지 않는다.
void exerciseGitTabs()
{
    using namespace hc::git;
    using hc::workspace::TabLockKind;
    QVERIFY(localOnly_);
    QTemporaryDir Root;
    QVERIFY(Root.isValid());
    const auto Source = Root.filePath("PhotoNote"), Out = Root.filePath("out");
    QVERIFY(QDir().mkpath(Source) && QDir().mkpath(Out));
    const auto Git = [&](QStringList Args) { return hc::test::RunGit(Source, Args); };
    Git({"init", "-q"});
    hc::test::WriteFile(QDir(Source).filePath("src/자료 #1/one.txt"), "one\n");
    hc::test::WriteFile(QDir(Source).filePath("src/view.cpp"), "view\n");
    hc::test::WriteFile(QDir(Source).filePath("src/A/upper.txt"), "upper\n");
    const auto First = hc::test::Commit(Source, "parent", 1);
    Git({"archive", "--format=zip", "-o", "src/files.zip", "HEAD", "src/view.cpp"});
    const auto Second = hc::test::Commit(Source, "commit", 2);
    auto Opened = Repository::Open(Source, hc::defaults::Git(), {});
    QVERIFY(Opened.HasValue());
    const auto Id = Opened.Value()->Info().id_;
    auto& Registry = RepositoryRegistry::Shared();
    Registry.NoteOpened(Id, {First, "v1.0", {}, QDateTime::currentDateTimeUtc()});
    Registry.NoteOpened(Id, {Second, "main", "refs/heads/main", QDateTime::currentDateTimeUtc()});
    QTRY_VERIFY_WITH_TIMEOUT(Registry.Opened(Id, Second) && Registry.Opened(Id, First), 5000);
    const auto At = [&](const QByteArray& Commit, const QByteArray& Folder = {}) { return Location{Id, Commit, Folder, true}; };
    auto* Panel = panels_.front();
    auto* Peer = panels_.back();
    auto* Tabs = main_->Tabs();
    const auto Ready = [&](CmpPanel* Side, const QString& To) {
        return QTest::qWaitFor([&] {
            auto* M = qobject_cast<CFSModel*>(model(Side));
            return M && !M->IsLoading() && !M->HasPlaceholder() && M->rowCount() > 0 && Side->CurrentPath() == To;
        }, 15000);
    };
    const auto Go = [&](CmpPanel* Side, const QString& To) { Side->ChangeCurrentPath(To, {}); return Ready(Side, To); };
    const auto Local = [&](CmpPanel* Side, const QString& To) {
        Side->ChangeCurrentPath(To, {});
        return QTest::qWaitFor([&] {
            auto* M = qobject_cast<CFSModel*>(model(Side));
            return M && !M->IsLoading() && !M->HasPlaceholder() && QDir::cleanPath(QDir::fromNativeSeparators(Side->CurrentPath())) == QDir::cleanPath(QDir::fromNativeSeparators(To));
        }, 15000);
    };
    // 탭 목록, 닫은 탭, 탭 묶음이 쓰는 글자를 모두 모아 내부 주소가 있는지 본다.
    const auto Leak = [&] {
        QStringList Shown;
        for (auto* Side : {Panel, Peer})
            for (int I = 0; I < Side->TabCount(); ++I) {
                const auto Info = Side->DescribeTab(I);
                Shown << Info.title_ << Info.note_ << Info.place_ << Side->DescribeName(I).second << Side->TabStrip()->tabBar()->tabToolTip(I) << Side->TabStrip()->tabBar()->tabText(I);
            }
        for (const auto& Closed : Tabs->ClosedTabs()) Shown << CmpPanel::PlaceTitle(Closed.tab_) << CmpPanel::PlaceText(Closed.tab_);
        for (const auto& Text : Shown) if (Text.contains("git:", Qt::CaseInsensitive) || Text.contains(Id, Qt::CaseInsensitive)) return Text;
        return QString{};
    };
    const auto Current = [&](CmpPanel* Side) { return Side->DescribeTab(Side->CurrentTabIndex()); };
    const auto Picture = [](const QIcon& Icon) { return Icon.pixmap(16, 16).toImage(); };
    const auto Settings = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject();
    const auto Cleanup = qScopeGuard([&] {
        hc::settings::AppSettings().Put(hc::settings::Section::General, Settings);
        if (auto* Popup = QApplication::activePopupWidget()) Popup->close();
        for (auto* Side : {Panel, Peer}) {
            for (int I = 0; I < Side->TabCount(); ++I) Side->SetTabLock(I, TabLockKind::None);
            for (int Before = 0; Side->TabCount() > 1 && Before != Side->TabCount();) { Before = Side->TabCount(); Side->CloseTab(); }
            Local(Side, unc_);
        }
    });
    QVERIFY(Local(Peer, Out));
    const auto Folder = Address(At(First, "src/자료 #1")), Src = Address(At(First, "src")), Top = Address(At(First));
    QVERIFY(Go(Panel, Folder));
    QCOMPARE(Current(Panel).title_, QString("자료 #1 @ v1.0"));
    QVERIFY2(Current(Panel).place_.contains("PhotoNote") && Current(Panel).place_.contains("v1.0"), qPrintable(Current(Panel).place_));
    QCOMPARE(Picture(Current(Panel).icon_), Picture(fm::style::menuIcon(u"commit", Panel)));
    QCOMPARE(Leak(), QString{});

    // 상위 폴더를 새 탭으로: 커밋 안에서 한 단계씩 올라가고 떠나온 폴더에 커서를 둔다. 맨 위에서는 갈 곳이 없다.
    const int Count = Panel->TabCount();
    for (const auto& [To, Name] : {std::pair{Src, QString("자료 #1")}, std::pair{Top, QString("src")}}) {
        const auto Up = Panel->ParentTab(Panel->CurrentTabIndex());
        QVERIFY(Up);
        QCOMPARE(QString::fromStdString(Up->location_.root_), To);
        QVERIFY(Panel->OpenFolderTab(*Up, Panel->CurrentTabIndex()) >= 0);
        QVERIFY(Ready(Panel, To));
        auto* Grid = qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex()));
        QVERIFY(Grid);
        QTRY_VERIFY_WITH_TIMEOUT(Grid->CaptureFocus().contains(QString::fromLatin1(Name.toUtf8().toPercentEncoding())) || Grid->CaptureFocus().contains(Name), 5000);
    }
    QCOMPARE(Panel->TabCount(), Count + 2);
    QCOMPARE(Current(Panel).title_, QString("PhotoNote @ v1.0"));
    QVERIFY(!Panel->ParentPlace(Panel->CurrentTabIndex()));
    QCOMPARE(Panel->FindPlace(ToLocator(At(First, "src"))) >= 0, true);
    // 대소문자만 다른 폴더는 다른 위치다.
    QCOMPARE(Panel->FindPlace(ToLocator(At(First, "SRC"))), -1);

    // 폴더 고정: 다른 폴더로 가면 잠긴 탭은 그대로 두고 새 탭이 그 폴더를 연다.
    QVERIFY(Go(Panel, Src));
    const auto Locked = Panel->TabIds().value(Panel->CurrentTabIndex());
    Panel->SetTabLock(Panel->CurrentTabIndex(), TabLockKind::Closed);
    const int Before = Panel->TabCount();
    QVERIFY(Go(Panel, Address(At(First, "src/A"))));
    QCOMPARE(Panel->TabCount(), Before + 1);
    QCOMPARE(Panel->DescribeTab(Panel->FindTab(Locked)).title_, QString("src @ v1.0"));
    QCOMPARE(Current(Panel).title_, QString("A @ v1.0"));
    QCOMPARE(Leak(), QString{});
    Panel->ActivateTab(Panel->FindTab(Locked));
    QVERIFY(Ready(Panel, Src));
    // 이동 허용: 떠난 것을 표시하고 잠근 커밋 폴더로 돌아온다. 압축 파일 안으로 들어간 것도 떠난 것이다.
    Panel->SetTabLock(Panel->CurrentTabIndex(), TabLockKind::Open);
    QVERIFY(Go(Panel, Address(At(Second, "src"))));
    QVERIFY(Current(Panel).away_);
    QCOMPARE(Current(Panel).title_, QString("src @ v1.0"));
    QCOMPARE(Current(Panel).note_, QString("› src @ main"));
    Panel->ReturnToLock(Panel->CurrentTabIndex());
    QVERIFY(Ready(Panel, Src));
    QVERIFY(!Current(Panel).away_);
    Panel->SetTabLock(Panel->CurrentTabIndex(), TabLockKind::None);

    // 닫은 탭: 이름과 위치를 그대로 보이고 같은 커밋 폴더를 다시 연다.
    const auto Closing = Panel->TabCount();
    Panel->RequestCloseTab(Panel->CurrentTabIndex());
    QTRY_COMPARE(Panel->TabCount(), Closing - 1);
    QVERIFY(!Tabs->ClosedTabs().isEmpty());
    QCOMPARE(CmpPanel::PlaceTitle(Tabs->ClosedTabs().first().tab_), QString("src @ v1.0"));
    QCOMPARE(Leak(), QString{});
    Tabs->Reopen();
    QVERIFY(Ready(Panel, Src));

    // 같은 폴더의 중복 탭과 복제, 반대쪽으로 복사.
    Panel->DuplicateTab(Panel->CurrentTabIndex());
    QVERIFY(Ready(Panel, Src));
    QVERIFY(!Panel->DuplicatePlaces().isEmpty());
    Panel->CloseTabs(Panel->DuplicatePlaces());
    QVERIFY(Panel->DuplicatePlaces().isEmpty());
    const int Other = Peer->TabCount();
    QVERIFY(Panel->CopyTabTo(Peer, Panel->CurrentTabIndex()));
    QCOMPARE(Peer->TabCount(), Other + 1);
    QVERIFY(Ready(Peer, Src));
    QCOMPARE(Current(Peer).title_, QString("src @ v1.0"));

    // 탭 묶음: 설정에 적었다가 읽은 탭도 아직 열지 않은 상태에서 이름, 위치와 그림을 안다.
    hc::tabs::Group Group{"git", {Panel->CaptureWorkspace(Panel->CurrentTabIndex()).tabs_.value(0)}, {}, false};
    auto Second1 = Group.left_.first();
    Second1.location_ = ToLocator(At(Second, "src"));
    Second1.view_ = {};
    Group.left_.append(Second1);
    if (CPanelSet::Owner(Panel)->IndexOf(Panel) != 0) std::swap(Group.left_, Group.right_);
    const auto Read = hc::tabs::ReadGroups(QJsonObject{{"version", 1}, {"items", QJsonArray{hc::tabs::EncodeGroup(Group)}}});
    QCOMPARE(Read.size(), 1);
    const int Grouped = Panel->TabCount();
    QCOMPARE(Tabs->OpenGroup(Read.first()), 2);
    QCOMPARE(Panel->TabCount(), Grouped + 2);
    const auto Waiting = Panel->DescribeTab(Panel->TabCount() - 1);
    QCOMPARE(Waiting.title_, QString("src @ main"));
    QCOMPARE(Picture(Waiting.icon_), Picture(fm::style::menuIcon(u"commit", Panel)));
    QCOMPARE(Leak(), QString{});
    QVERIFY(Ready(Panel, Src));
    // 아직 열지 않은 커밋 탭은 끌어 온 파일을 받지 않는다.
    QMimeData Files;
    Files.setUrls({QUrl::fromLocalFile(QDir(Source).filePath("src/view.cpp"))});
    QDragEnterEvent Enter(QPoint(), Qt::CopyAction | Qt::MoveAction, &Files, Qt::LeftButton, Qt::NoModifier);
    QVERIFY(!Panel->TabFileDrag(&Enter, Panel->TabCount() - 1, Panel->TabStrip()));
    QVERIFY(!Enter.isAccepted());

    // 커밋 안의 압축 파일: 목록에는 커밋 폴더로 적고, 상위 폴더는 압축 파일이 있는 커밋 폴더다.
    QVERIFY(Go(Panel, Address(At(Second, "src"))));
    auto* M = qobject_cast<CFSModel*>(model(Panel));
    QModelIndex Zip;
    for (int I = 0; I < M->rowCount(); ++I) if (const auto Item = M->GetFileInfo(M->index(I, 0)); Item && Item->Name_ == "files.zip") Zip = M->index(I, 0);
    QVERIFY(Zip.isValid());
    Panel->SetTabLock(Panel->CurrentTabIndex(), TabLockKind::Open);
    emit Panel->sig_NotifyPanelActivated();
    TyStCommandMgr::GetInstance()->Bridge()->Dispatch("hc.navigate.enterFile", {}, "test", qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex()))->ViewIndex(Zip));
    QTRY_VERIFY_WITH_TIMEOUT(M->GetRoot() && M->GetRoot()->property("hc.git.mount").isValid() && !M->IsLoading(), 15000);
    QVERIFY(Current(Panel).away_);
    QCOMPARE(Leak(), QString{});
    const auto Out1 = Panel->ParentPlace(Panel->CurrentTabIndex());
    QVERIFY(Out1);
    QCOMPARE(QString::fromStdString(Out1->root_), Address(At(Second, "src")));
    Panel->ReturnToLock(Panel->CurrentTabIndex());
    QVERIFY(Ready(Panel, Address(At(Second, "src"))));
    Panel->SetTabLock(Panel->CurrentTabIndex(), TabLockKind::None);

    // 이력 화면: 도구 탭으로 적고, 화면 안에서 누른 탭 단축키도 듣는다.
    QVERIFY(Local(Panel, Source));
    emit Panel->sig_NotifyPanelActivated();
    QVERIFY(TyStCommandMgr::GetInstance()->Bridge()->ExecuteCommand("hc.git.history", {}));
    QTRY_VERIFY_WITH_TIMEOUT(GitPanel::Page(Panel->GetFocusView(Panel->CurrentTabIndex())) || GitPanel::Page(Peer->GetFocusView(Peer->CurrentTabIndex())), 10000);
    auto* Side = GitPanel::Page(Panel->GetFocusView(Panel->CurrentTabIndex())) ? Panel : Peer;
    auto* Page = GitPanel::Page(Side->GetFocusView(Side->CurrentTabIndex()));
    QVERIFY(Current(Side).tool_);
    QVERIFY2(Current(Side).title_.contains("PhotoNote"), qPrintable(Current(Side).title_));
    QCOMPARE(Picture(Current(Side).icon_), Picture(fm::style::menuIcon(u"branch", Side)));
    const auto Saved = Side->CaptureWorkspace(Side->CurrentTabIndex()).tabs_.value(0);
    QCOMPARE(CmpPanel::PlaceTitle(Saved), Current(Side).title_);
    QCOMPARE(Leak(), QString{});
    emit Side->sig_NotifyPanelActivated();
    Page->FocusContent();
    auto* Inside = Page->focusWidget() ? Page->focusWidget() : static_cast<QWidget*>(Page);
    QTest::keyClick(Inside, Qt::Key_F10, Qt::ControlModifier);
    QTRY_VERIFY_WITH_TIMEOUT(QApplication::activePopupWidget() && QApplication::activePopupWidget()->objectName() == "hc.tabMenu", 3000);
    QApplication::activePopupWidget()->close();
}
