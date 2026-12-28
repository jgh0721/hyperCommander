/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

// 패널이 셋 이상일 때 커밋 비교의 짝, 차이 화면의 주인, 기록이 열리는 자리.
void exerciseGitPair()
{
    using namespace hc::git;
    QVERIFY(localOnly_);
    auto* Set = main_->Panels();
    auto *L = panels_.front(), *R = panels_.back();
    const auto Workspace = main_->CaptureWorkspace();
    const auto Restore = qScopeGuard([&] {
        Set->Pin(nullptr);
        for (auto* Panel : Set->Panels()) if (Panel != L && Panel != R) Set->Close(Panel);
        main_->RestoreWorkspace(Workspace);
        main_->showNormal();
    });
    // 셋으로 나눌 자리. 오프스크린의 화면은 작다.
    main_->showNormal();
    main_->resize(1600, 1000);
    QTemporaryDir Root;
    QVERIFY(Root.isValid());
    const auto Repository = Root.filePath("Pair"), Plain = Root.filePath("plain");
    QVERIFY(QDir().mkpath(Repository) && QDir().mkpath(Plain));
    const auto Git = [&](const QStringList& Arguments) { return hc::test::RunGit(Repository, Arguments); };
    Git({"init", "-q"});
    const auto Write = [&](const QString& Name, const QByteArray& Bytes) { hc::test::WriteFile(QDir(Repository).filePath(Name), Bytes); };
    Write("src/view.cpp", "one\n");
    Write("src/deep/a.txt", "a\n");
    const auto First = hc::test::Commit(Repository, "first", 1);
    Write("src/view.cpp", "two\n");
    const auto Second = hc::test::Commit(Repository, "second", 2);
    hc::test::WriteFile(QDir(Plain).filePath("plain.txt"), "plain");
    QString Id;
    {
        const auto Opened = Repository::Open(Repository, hc::defaults::Git(), {});
        QVERIFY(Opened.HasValue());
        Id = Opened.Value()->Info().id_;
    }
    const auto At = [&](const QByteArray& Commit, const QByteArray& Path) { return Address(Location{Id, Commit, Path, true}); };
    const auto Shows = [&](CmpPanel* P, const QString& Folder) {
        return QTest::qWaitFor([&] {
            auto* M = qobject_cast<CFSModel*>(model(P));
            return M && M->GetRoot() && !M->IsLoading() && !M->HasPlaceholder() && M->CanUseSnapshot()
                && (IsGit(Folder) ? P->CurrentPath() == Folder : QDir(P->CurrentPath()) == QDir(Folder));
        }, 20000);
    };
    const auto Go = [&](CmpPanel* P, const QString& Folder) { P->ChangeCurrentPath(Folder, {}); return Shows(P, Folder); };
    const auto Use = [](CmpPanel* P) { emit P->sig_NotifyPanelActivated(); };
    const auto Link = [](CmpPanel* P) { return P->findChild<QPushButton*>("hc.git.link"); };
    const auto Paired = [&](CmpPanel* A, CmpPanel* B) { return A->Git()->TwoCommits() && B->Git()->TwoCommits() && !Link(A)->isHidden() && !Link(B)->isHidden(); };
    QVERIFY(Go(L, At(First, "src")) && Go(R, At(Second, "src")));
    QTRY_VERIFY_WITH_TIMEOUT(Paired(L, R), 15000);

    // 보통 폴더를 하나 더 열어도 마주 보던 짝은 그대로다.
    Use(R);
    auto* C = Set->Split(R, hc::workspace::Edge::Bottom);
    if (!C) C = Set->Split(R, hc::workspace::Edge::Right);
    if (!C) QSKIP("화면이 작아 패널을 셋으로 나눌 수 없다");
    QVERIFY(Go(C, Plain));
    Use(L);
    QCOMPARE(Set->Target(L), C);
    QVERIFY(Paired(L, R));
    QVERIFY(Link(L)->isChecked() && Link(R)->isChecked());
    // 대상이 C 여도 함께 움직이는 것은 짝인 R 이다.
    QVERIFY(Go(L, At(First, "src/deep")));
    QVERIFY(Shows(R, At(Second, "src/deep")));
    QCOMPARE(QDir(C->CurrentPath()), QDir(Plain));
    // 복사는 대상 폴더로 판단한다.
    QVERIFY(!L->Git()->Blocked("hc.file.copy"));
    Set->Pin(R);
    QVERIFY(L->Git()->Blocked("hc.file.copy"));
    Set->Pin(nullptr);

    // 셋째도 커밋을 열면 이미 맺은 짝을 건드리지 않는다.
    QVERIFY(Go(C, At(First, "src")));
    QVERIFY(!C->Git()->TwoCommits());
    QVERIFY(Paired(L, R));
    QVERIFY(Go(C, At(First, "")));
    QCOMPARE(L->CurrentPath(), At(First, "src/deep"));
    QCOMPARE(R->CurrentPath(), At(Second, "src/deep"));

    // 짝을 푼 사실은 그 탭끼리 기억한다. 다른 탭에 갔다가 돌아와도 따라가지 않는다.
    QVERIFY(Go(C, Plain));
    Use(L);
    QVERIFY(L->Git()->Execute("hc.git.linkPanels"));
    QVERIFY(!Link(L)->isChecked() && !Link(R)->isChecked());
    hc::workspace::TabState Other;
    Other.id_ = "pair-other";
    Other.location_ = {hc::storage::LocatorKind::Local, QDir::toNativeSeparators(Plain).toStdString()};
    const int Tab = L->CurrentTabIndex();
    QVERIFY(L->InsertTab(Other, L->TabCount(), true) >= 0);
    QVERIFY(Shows(L, Plain));
    QTRY_VERIFY_WITH_TIMEOUT(!R->Git()->TwoCommits(), 10000);
    L->findChild<QTabWidget*>("tabWidget")->setCurrentIndex(Tab);
    QTRY_VERIFY_WITH_TIMEOUT(Paired(L, R), 10000);
    QVERIFY(!Link(L)->isChecked() && !Link(R)->isChecked());
    QVERIFY(Go(L, At(First, "src")));
    QTest::qWait(500);
    QCOMPARE(R->CurrentPath(), At(Second, "src/deep"));

    // 차이 화면은 연 패널이 닫는다. 그 사이에 대상이 바뀌어도 새로 하나 더 열지 않는다.
    QVERIFY(Go(R, Plain));
    QTRY_VERIFY_WITH_TIMEOUT(!L->Git()->TwoCommits(), 10000);
    Use(C);
    Use(L);
    QCOMPARE(Set->Target(L), C);
    auto* M = qobject_cast<CFSModel*>(model(L));
    const auto View = [&] {
        for (int Row = 0; Row < M->rowCount(); ++Row)
            if (const auto Item = M->index(Row, 0); M->GetName(Item) == "view.cpp") return static_cast<CGridView*>(L->GetFocusView(L->CurrentTabIndex()))->ViewIndex(Item);
        return QModelIndex{};
    };
    QTRY_VERIFY_WITH_TIMEOUT(!M->IsLoading() && View().isValid() && M->property("hc.git.values").toHash().contains("done"), 15000);
    const auto Diffs = [&] { return main_->findChildren<hc::git::ui::DiffView*>().size(); };
    QVERIFY(L->Git()->Execute("hc.viewer.quick", View()));
    QTRY_COMPARE_WITH_TIMEOUT(Diffs(), 1, 10000);
    QVERIFY(C->findChild<hc::git::ui::DiffView*>());
    QCOMPARE(L->Git()->Preview(), C->GetFocusView(C->CurrentTabIndex()));
    Use(R);
    Use(L);
    QCOMPARE(Set->Target(L), R);
    L->Git()->FollowSelection();
    QCOMPARE(Diffs(), 1);
    QVERIFY(L->Git()->Execute("hc.viewer.close"));
    QTRY_COMPARE(Diffs(), 0);
    QVERIFY(qobject_cast<CGridView*>(C->GetFocusView(C->CurrentTabIndex())));

    // 저장소를 여는 동안 다른 패널을 써도 기록은 처음 대상에 열리고, 그 패널이 없어졌으면 열리지 않는다.
    const auto Pages = [&](CmpPanel* P) {
        int Result = 0;
        for (int Index = 0; Index < P->TabCount(); ++Index) if (GitPanel::Page(P->GetFocusView(Index))) ++Result;
        return Result;
    };
    QVERIFY(Go(L, QDir(Repository).filePath("src")));
    QTRY_VERIFY_WITH_TIMEOUT((M = qobject_cast<CFSModel*>(model(L))) && !M->IsLoading() && View().isValid(), 15000);
    Set->Pin(C);
    QVERIFY(L->Git()->Execute("hc.git.fileHistory", View()));
    Set->Pin(R);
    QTRY_COMPARE_WITH_TIMEOUT(Pages(C), 1, 15000);
    QCOMPARE(Pages(R), 0);
    Use(L);
    Set->Pin(C);
    QVERIFY(L->Git()->Execute("hc.git.fileHistory", View()));
    QVERIFY(Set->Close(C));
    QTest::qWait(1500);
    QCOMPARE(Pages(L) + Pages(R), 0);

    // 옆에 열어 둔 차이 화면은 저장했다가 다시 열 때 같은 자리에 돌아온다. 지금 파일과 다른 커밋이어야 차이가 열린다.
    QVERIFY(Go(L, At(First, "src")) && Go(R, Plain));
    QTRY_VERIFY_WITH_TIMEOUT((M = qobject_cast<CFSModel*>(model(L))) && !M->IsLoading() && View().isValid() && M->property("hc.git.values").toHash().contains("done"), 15000);
    static_cast<CGridView*>(L->GetFocusView(L->CurrentTabIndex()))->BaseView()->setFocusedRowIndex(View().row());
    Use(L);
    QVERIFY(L->Git()->Execute("hc.viewer.quick", View()));
    QTRY_VERIFY_WITH_TIMEOUT(L->Git()->Preview() && R->findChild<hc::git::ui::DiffView*>(), 10000);
    {
        auto* Manager = main_->Workspaces();
        const auto Home = Manager->Current()->Id();
        // 0 그대로, 1 고른 커밋이 없어짐, 2 그 자리에 다른 탭을 열어 둠.
        for (int Case = 0; Case < 3; ++Case) {
            auto Value = Manager->Copy(Home, "Diff");
            QCOMPARE(Value.panels_.size(), 2);
            auto& Source = Value.panels_[0].tabs_[Value.panels_[0].active_];
            auto Detail = hc::workspace::DetailOf(Source);
            QCOMPARE(Detail["type"].toString(), QString("git"));
            QCOMPARE(Detail["panel"].toString(), Value.panels_[1].id_);
            if (Case == 1) {
                Detail["view"] = QJsonObject{{"diff", "gone"}};
                hc::workspace::SetDetail(Source, Detail);
            }
            if (Case == 2) {
                auto Other = Value.panels_[1].tabs_[Value.panels_[1].active_];
                Other.id_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
                Value.panels_[1].tabs_.append(Other);
                Value.panels_[1].active_ = int(Value.panels_[1].tabs_.size()) - 1;
            }
            const auto* Added = Manager->Add(Value);
            QVERIFY(Added);
            const auto Copied = Added->Id();
            QVERIFY(Manager->Switch(Copied));
            auto* Shown = Manager->Current()->Panels();
            if (Case == 0) {
                QTRY_VERIFY_WITH_TIMEOUT(Shown->At(0)->Git() && Shown->At(0)->Git()->Preview(), 25000);
                QCOMPARE(Shown->At(1)->GetFocusView(Shown->At(1)->CurrentTabIndex()), Shown->At(0)->Git()->Preview());
            } else {
                QVERIFY(Shows(Shown->At(0), At(First, "src")));
                QTest::qWait(4000);
                QVERIFY(!Shown->At(0)->Git()->Preview());
                QVERIFY(qobject_cast<CGridView*>(Shown->At(1)->GetFocusView(Shown->At(1)->CurrentTabIndex())));
                QVERIFY(!QApplication::activeModalWidget());
            }
            QCOMPARE(Shown->Active(), Shown->At(0));
            QVERIFY(Manager->Switch(Home));
            QVERIFY(L->Git()->Preview());
            QVERIFY(Manager->Remove(Copied));
            Manager->Discard(Copied);
        }
    }
    QVERIFY(L->Git()->Execute("hc.viewer.close"));

    // 둘로 돌아오면 전처럼 반대편과 마주 본다.
    QVERIFY(Go(L, At(First, "src")) && Go(R, At(Second, "src")));
    QTRY_VERIFY_WITH_TIMEOUT(Paired(L, R), 15000);
    QVERIFY(Link(L)->isChecked());
}
