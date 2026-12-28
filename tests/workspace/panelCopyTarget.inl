    static bool enterPanelFolder(CmpPanel* Panel, const QString& File)
    {
        using User = hc::remote::test::PanelUser;
        auto* Files = User::Model(Panel);
        if (!Files || !User::Select(Panel, {File})) return false;
        const auto Old = Files->WorkspaceLocation();
        auto* View = static_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex()));
        for (int Row = 0; Row < Files->rowCount(); ++Row) {
            const auto Item = Files->GetFileInfo(Files->index(Row, 0));
            if (!Item || Item->Name_ != File) continue;
            Panel->ReturnOnCurrentTab(View->ViewIndex(Files->index(Row, 0)));
            return QTest::qWaitFor([&] { return !Files->IsLoading() && Files->CanUseSnapshot() && Files->WorkspaceLocation() != Old; }, 12000);
        }
        return false;
    }

    void checkPanelCopyTargetPeerUi() { checkPanelCopyTargetUi(true); }

    void checkPanelCopyTargetUi(bool PeerOnly = false)
    {
        using namespace hc::ui::workspace;
        hc::tests::PanelHarness H(main_);
        QVERIFY(H.Prepare({"first.txt", "second.txt", "third.txt", "fourth.txt", "fifth.txt", "sixth.txt"}));
        auto* R = H.At(1);
        auto* Set = H.Set();
        auto* Manager = main_->Workspaces();
        CmpPanel* Third = nullptr;
        enum class Pick { Two, Three, Other, Typed, Changed, Gone, Archive, Peer, Back };
        QString Other, OtherPanel;
        const auto ArchiveFile = H.Path("pack/into.7z");
        hc::remote::test::PeerDisk Disk;
        hc::remote::test::PeerPc Receiver;
        const auto PcId = hc::remote::profiles::NewId();
        const auto Restore = qScopeGuard([&] {
            if (!Other.isEmpty() && Manager->Remove(Other)) Manager->Discard(Other);
            if (PeerOnly) {
                auto& Sessions = hc::remote::panel::Sessions::Shared();
                if (auto Client = std::exchange(Sessions.client_, {})) Client->Stop();
                Sessions.links_.clear();
                hc::remote::peer::ForgetComputer(hc::settings::Paths().directory_, PcId);
            }
        });
        const auto Try = [&](const QString& Name, Pick Which, const QString& Expected) {
            if (QTest::currentTestFailed()) return;
            qInfo() << "copy destination" << Name << int(Which) << Expected;
            const auto SourceReady = [&] {
                auto* Model = H.Model(0);
                return Model && !Model->IsLoading() && Model->CanUseSnapshot();
            };
            // 직전 작업이 끝나도 원본 목록의 새로 고침은 이어질 수 있다.
            const auto WaitForSource = [&](QWidget* Accept = nullptr) {
                QElapsedTimer Quiet;
                return QTest::qWaitFor([&] {
                    if (!SourceReady() || (Accept && !Accept->isEnabled())) Quiet.invalidate();
                    else if (!Quiet.isValid()) Quiet.start();
                    return Quiet.isValid() && Quiet.elapsed() >= 150;
                }, 8000);
            };
            const auto ReportSubmitError = [&] {
                if (auto* Error = main_->findChild<QDialog*>("hc.operation.submitError")) {
                    if (auto* Panel = Error->findChild<fm::ui::ErrorPanel*>("hc.dialog.error"))
                        qInfo() << "submitError" << Panel->detailsSummary() << Panel->detailsText();
                    else for (auto* Text : Error->findChildren<QLabel*>()) qInfo() << "submitError" << Text->text();
                    Error->reject();
                }
            };
            QVERIFY(WaitForSource());
            QVERIFY(H.Focus(0, Name));
            auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
            auto& Scheduler = Bridge->FileJobs()->Scheduler();
            std::set<std::string> Prior;
            for (const auto& Job : Scheduler.Snapshots()) Prior.insert(Job.id_);
            const auto ArchiveCheck = qScopeGuard([&] {
                if (Which != Pick::Archive && Which != Pick::Back) return;
                const auto All = packed(ArchiveFile);
                for (auto It = All.cbegin(); It != All.cend(); ++It) qInfo() << "7z entry" << It.key() << It.value().size();
                if (!QTest::currentTestFailed()) return;
                H.Capture("archive-target-failure");
                const auto Dir = qEnvironmentVariable("HC_UI_ARTIFACT_DIR");
                if (!Dir.isEmpty()) qInfo() << "saved 7z" << QFile::copy(ArchiveFile, QDir(Dir).filePath("failed-into.7z"));
                ReportSubmitError();
            });
            if (Which == Pick::Archive) {
                // m5에서 일반 폴더의 옵션을 압축 파일에 그대로 적용했던 요청.
                auto* Files = hc::remote::test::PanelUser::Model(Third);
                QVERIFY(Files && Files->GetRoot());
                const auto Folder = Files->GetRoot()->ReadLocation(Files->GetCurrentPathWithRoot());
                QVERIFY(!Folder.nesting_.empty());
                QCOMPARE(QString::fromStdString(Folder.nesting_.back().entry_), "/sub");
                const auto At = QString::fromStdString(hc::storage::Serialize(Folder));
                auto Old = Bridge->Dispatch("hc.file.copy", {{"destination", At}, {"destinationLocation", At},
                    {"copyMetadata", true}, {"copyStreams", true}, {"copyPattern", QStringLiteral("*")}}, "test");
                QTRY_VERIFY(Old.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready);
                const auto Rejected = Old.get();
                QVERIFY(!Rejected.HasValue());
                qInfo() << "archive m5 error" << Rejected.Failure().code_.c_str();
                QCOMPARE(QString::fromStdString(Rejected.Failure().code_), "archive-copy-options-pending");
                QCOMPARE(Scheduler.Snapshots().size(), Prior.size());
            }
            QTimer Timer;
            bool Seen = false;
            connect(&Timer, &QTimer::timeout, &Timer, [&] {
                auto* Box = QApplication::activeModalWidget();
                if (!Box || Box->objectName() != "hc.dialog.fileOperation") return;
                Timer.stop();
                auto* Dialog = static_cast<hc::ui::FileOperationDialog*>(Box);
                const auto Cancel = qScopeGuard([&] { if (!Seen) Dialog->reject(); });
                QTimer::singleShot(15000, Dialog, &QDialog::reject);
                auto* Button = Dialog->findChild<QPushButton*>("hc.target.panel");
                auto* Input = Dialog->findChild<QLineEdit*>("hc.operation.editor");
                QVERIFY(Input);
                if (Which == Pick::Two) {
                    QVERIFY(!Button);
                } else {
                    QVERIFY(Button && Button->isVisible());
                    // 대상 패널 칸과 충돌 처리 칸은 같은 자리에서 시작한다.
                    auto* Policy = Dialog->findChild<QComboBox*>("hc.operation.conflict");
                    QVERIFY(Policy);
                    QTRY_COMPARE(Button->mapTo(Dialog, QPoint()).x(), Policy->mapTo(Dialog, QPoint()).x());
                    if (Which == Pick::Archive || Which == Pick::Back) {
                        auto* Streams = Dialog->findChild<QCheckBox*>("hc.operation.streams");
                        QVERIFY(Streams && Streams->isEnabled());
                        qInfo() << "initial ADS" << Streams->isChecked();
                        Streams->setChecked(true);
                        QVERIFY(Dialog->CopyStreams());
                    }
                    Button->click();
                    auto* Popup = QApplication::activePopupWidget();
                    QVERIFY(Popup);
                    if (Which == Pick::Three) {
                        H.Capture("copy-target");
                        qInfo() << "CopyTarget dialog/button/popup" << Dialog->size() << Button->size() << Popup->size();
                    }
                    if (Which == Pick::Other || Which == Pick::Peer) {
                        auto* Go = Popup->findChild<QPushButton*>("hc.target.other");
                        QVERIFY(Go && Go->isEnabled());
                        Go->click();
                        auto* Picker = Dialog->findChild<CTabSendDialog*>();
                        QVERIFY(Picker);
                        Picker->Select(Other, OtherPanel);
                        QTest::keyClick(Picker, Qt::Key_Return);
                        QCOMPARE(Dialog->TargetWorkspace(), Other);
                        QCOMPARE(Dialog->TargetPanel(), OtherPanel);
                        if (Which == Pick::Peer) QVERIFY(!Dialog->CopyStreams() && !Dialog->CopyAcl());
                    } else {
                        QPushButton* Into = nullptr;
                        for (auto* Row : Popup->findChildren<QPushButton*>())
                            if (Row->property("hc.panelId").toString() == Third->Id()) Into = Row;
                        QVERIFY(Into && Into->isEnabled());
                        Into->click();
                        QCOMPARE(Dialog->TargetPanel(), Third->Id());
                        if (Which == Pick::Archive || Which == Pick::Back) {
                            const auto At = hc::storage::ParseLocator(Dialog->TargetLocation());
                            QVERIFY(At.HasValue() && !At.Value().nesting_.empty());
                            QCOMPARE(QString::fromStdString(At.Value().nesting_.back().entry_), "/sub");
                            QVERIFY(!Dialog->CopyEngine() && !Dialog->CopyStreams());
                            QVERIFY(!Dialog->findChild<QCheckBox*>("hc.operation.streams")->isEnabled());
                            if (Which == Pick::Back) {
                                Button->click();
                                auto* Again = QApplication::activePopupWidget();
                                QVERIFY(Again);
                                QPushButton* Plain = nullptr;
                                for (auto* Row : Again->findChildren<QPushButton*>())
                                    if (Row->property("hc.panelId").toString() == R->Id()) Plain = Row;
                                QVERIFY(Plain && Plain->isEnabled());
                                Plain->click();
                                QCOMPARE(Dialog->TargetPanel(), R->Id());
                                QVERIFY(Dialog->CopyEngine() && Dialog->CopyStreams());
                            }
                        }
                        if (Which == Pick::Typed) {
                            Input->setText(QDir::toNativeSeparators(Expected));
                            QVERIFY(Dialog->TargetPanel().isEmpty());
                        }
                        if (Which == Pick::Changed) QVERIFY(H.Go(Third, "changed"));
                    }
                }
                qInfo() << "chosen folder" << Input->text() << Dialog->TargetPanel();
                if (Which == Pick::Peer)
                    QVERIFY(!hc::remote::panel::Sessions::Shared().links_.contains(PcId));
                else if (Which == Pick::Archive)
                    QVERIFY(Input->text().contains("into.7z") && Input->text().contains("sub"));
                else QCOMPARE(QDir(Input->text()), QDir(Expected));
                QVERIFY(WaitForSource(Dialog->AcceptButton()));
                if (Which == Pick::Gone) QVERIFY(QDir().rename(Expected, H.Path("gone")));
                Dialog->AcceptButton()->click();
                if (Which == Pick::Gone) {
                    QTest::qWait(500);
                    QVERIFY(Dialog->isVisible());
                    Dialog->reject();
                }
                Seen = true;
            });
            QVERIFY(QTest::qWaitFor(SourceReady, 8000));
            Timer.start(40);
            const bool Move = Which == Pick::Other;
            QVERIFY(H.Run(Move ? "hc.file.move" : "hc.file.copy"));
            QVERIFY(Seen);
            const auto Destination = Expected + "/" + Name;
            if (Which == Pick::Gone) {
                QVERIFY(!QFile::exists(Destination) && !QFile::exists(H.Path("gone/" + Name)));
                return;
            }
            if (Which == Pick::Archive) {
                // 쓰는 중에 7z를 수백 번 다시 열지 않는다. 작업이 끝난 뒤에 한 번 읽는다.
                bool Completed = false;
                QVERIFY(QTest::qWaitFor([&] {
                    if (main_->findChild<QDialog*>("hc.operation.submitError")) return true;
                    for (const auto& Job : Scheduler.Snapshots()) {
                        if (Prior.contains(Job.id_) || !hc::operations::IsTerminal(Job.state_)) continue;
                        qInfo() << "archive job" << hc::operations::StateName(Job.state_) << (Job.error_ ? Job.error_->code_.c_str() : "");
                        Completed = Job.state_ == hc::operations::JobState::Completed;
                        return true;
                    }
                    return false;
                }, 30000));
                QVERIFY(Completed);
                const auto Result = packed(ArchiveFile);
                QCOMPARE(Result.value("sub/" + Name), "synthetic " + Name.toUtf8());
                QCOMPARE(Result.value("sub/old.txt"), QByteArray("old"));
                QVERIFY(!Result.contains(Name));
                QVERIFY(!QFile::exists(H.Folder(1) + "/" + Name));
                return;
            }
            const auto Submitted = QTest::qWaitFor([&] {
                return QFile::exists(Destination) || main_->findChild<QDialog*>("hc.operation.submitError");
            }, 20000);
            if (!Submitted || !QFile::exists(Destination)) {
                H.Capture("copy-failure-" + Name);
                ReportSubmitError();
                QFAIL(qPrintable("Missing " + Destination));
            }
            if (Move) QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(H.Folder(0) + "/" + Name), 15000);
            QFile Actual(Destination);
            QVERIFY(Actual.open(QIODevice::ReadOnly));
            QCOMPARE(Actual.readAll(), "synthetic " + Name.toUtf8());
            QTRY_COMPARE(QFile::exists(H.Folder(0) + "/" + Name), !Move);
            if (Which != Pick::Two && Which != Pick::Back) QVERIFY(!QFile::exists(H.Folder(1) + "/" + Name));
            if (Which == Pick::Changed) QVERIFY(!QFile::exists(H.Path("changed/" + Name)));
            for (auto* Dialog : main_->findChildren<QDialog*>("hc.fileJobs")) Dialog->hide();
        };

        if (!PeerOnly) Try("first.txt", Pick::Two, H.Folder(1));
        if (QTest::currentTestFailed()) return;
        QVERIFY(H.Room(R, hc::workspace::Edge::Bottom));
        Third = H.Split(R, hc::workspace::Edge::Bottom, "third");
        QVERIFY(Third);
        Set->Rename(R, "고른 사진");
        Set->Rename(Third, "NAS 백업");
        Set->Pin(R);
        QVERIFY(QDir().mkpath(H.Path("elsewhere")));
        QVERIFY(QDir().mkpath(H.Path("typed")));
        auto Saved = CWorkspaceManager::Blank("사진 정리", {}, hc::workspace::PanelLayout::Preset::One);
        Saved.panels_.first().tabs_ = {H.Tab("elsewhere")};
        if (PeerOnly) {
            QVERIFY(Disk.Folder("D/target"));
            QVERIFY(Receiver.Start(Disk.Config(PcId, "복사 시험 PC")));
            const auto Where = hc::remote::panel::OnPc(PcId, "D:/target");
            QVERIFY(Where);
            Saved.panels_.first().tabs_.first().location_ = *Where;
        }
        OtherPanel = Saved.activePanel_;
        auto* Page = Manager->Add(Saved);
        QVERIFY(Page);
        Other = Page->Id();
        if (PeerOnly) {
            Try("first.txt", Pick::Peer, Disk.At("D/target"));
            QVERIFY(!Page->IsBuilt());
            return;
        }
        Try("second.txt", Pick::Three, H.Path("third"));
        Try("third.txt", Pick::Other, H.Path("elsewhere"));
        QVERIFY(!Page->IsBuilt());
        Try("fourth.txt", Pick::Typed, H.Path("typed"));
        Try("fifth.txt", Pick::Changed, H.Path("third"));
        Try("first.txt", Pick::Gone, H.Path("changed"));
        if (QTest::currentTestFailed()) return;
        QVERIFY(QDir().mkpath(H.Path("pack")) && QDir().mkpath(H.Path("seed/sub")));
        QVERIFY(H.Put(H.Path("seed/sub/old.txt"), "old"));
        QVERIFY(pack(ArchiveFile, H.Path("seed"), {"sub/old.txt"}));
        QVERIFY(H.Go(Third, "pack"));
        QVERIFY(enterPanelFolder(Third, "into.7z") && enterPanelFolder(Third, "sub"));
        Try("sixth.txt", Pick::Archive, {});
        Try("fifth.txt", Pick::Back, H.Folder(1));
    }
