    // 실제 탭 이동과 같은 removeTab → insertTab을 사용한다. 외부 연결 없이 셸 출력과 키 전달을 확인한다.
    void checkTerminalParent(CmpPanel* From = nullptr, CmpPanel* To = nullptr)
    {
        QWidget Window;
        QHBoxLayout Row(&Window);
        QTabWidget A, B;
        Row.addWidget(&A); Row.addWidget(&B);
        Window.resize(1120, 480);
        auto* Page = new CTerminalPage({}, {}, {});
        auto* View = new hc::terminal::CTerminalView(Page);
        static_cast<QVBoxLayout*>(Page->layout())->insertWidget(0, View, 1);
        if (From) {
            QVERIFY(From->OpenToolTab(Page, "terminal") >= 0);
            QTRY_VERIFY(View->isVisible());
        } else {
            A.addTab(Page, "terminal");
            Window.show();
            QVERIFY(QTest::qWaitForWindowExposed(&Window));
            QVERIFY(A.winId() && B.winId());
        }
        const auto Handle = Page->winId();
        const auto Child = View->winId();
        QProcess Shell;
        connect(&Shell, &QProcess::readyReadStandardOutput, View, [&] { View->Feed(Shell.readAllStandardOutput()); });
        connect(View, &hc::terminal::CTerminalView::BytesReady, &Shell, [&](QByteArray Data) { Shell.write(Data.replace("\r", "\r\n")); });
        Shell.start(QDir::toNativeSeparators(qEnvironmentVariable("SystemRoot") + "/System32/cmd.exe"), {"/d", "/q"});
        QTRY_COMPARE(Shell.state(), QProcess::Running);
        const auto Process = Shell.processId();
        const auto Shown = [&] {
            const auto Grid = View->Grid();
            const auto First = View->CellRect({0, 0}), Last = View->CellRect({Grid.width()-1, Grid.height()-1});
            QTest::mousePress(View, Qt::LeftButton, Qt::ShiftModifier, First.center().toPoint() - QPoint(int(First.width()/2)-1, 0));
            QMouseEvent Move(QEvent::MouseMove, Last.center(), View->mapToGlobal(Last.center()), Qt::NoButton, Qt::LeftButton, Qt::ShiftModifier);
            QApplication::sendEvent(View, &Move);
            QTest::mouseRelease(View, Qt::LeftButton, Qt::ShiftModifier, Last.center().toPoint());
            const auto Text = View->SelectedText();
            QTest::mouseClick(View, Qt::LeftButton, Qt::ShiftModifier, First.center().toPoint());
            return Text;
        };
        Shell.write("echo HC-before\r\n");
        QTRY_VERIFY(Shown().contains("HC-before"));
        if (From) {
            QVERIFY(From->MoveCurrentTabTo(To));
            QCOMPARE(To->Terminal(), Page);
            QVERIFY(!From->isAncestorOf(Page));
        } else {
            A.removeTab(0);
            B.insertTab(0, Page, "terminal");
        }
        QTRY_VERIFY(View->isVisible());
        qInfo() << "terminal pid/page/view" << Process << Shell.processId() << Handle << Page->winId() << Child << View->winId();
        QCOMPARE(Page->winId(), Handle);
        QCOMPARE(View->winId(), Child);
        QCOMPARE(Shell.processId(), Process);
        QVERIFY(Shown().contains("HC-before"));
        QTest::keyClicks(View, "echo HC-after");
        QTest::keyClick(View, Qt::Key_Return);
        QTRY_VERIFY(Shown().contains("HC-after"));
        QVERIFY(Shown().contains("HC-before"));
        Shell.write("exit\r\n");
        QTRY_COMPARE(Shell.state(), QProcess::NotRunning);
        if (From) {
            const auto Count = To->TabCount();
            emit Page->closeRequested();
            QCOMPARE(To->TabCount(), Count - 1);
        }
    }

    void checkViewerParent(CmpPanel* From = nullptr, CmpPanel* To = nullptr)
    {
        QTemporaryDir Directory; QVERIFY(Directory.isValid());
        QFile File(Directory.filePath("panel.txt"));
        QVERIFY(File.open(QIODevice::WriteOnly)); File.write("HC viewer test\r\nSecond line"); File.close();
        const auto Catalog = hc::document::BuildDocumentHandlerCatalog(hc::settings::AppSettings(), QCoreApplication::applicationDirPath());
        const auto Found = Catalog.targets_.find("builtin.hyperviewer"); QVERIFY(Found != Catalog.targets_.end());
        auto Provider = hc::storage::MakeNativeReadProvider(hc::storage::LocatorKind::Local);
        const auto Entry = Provider->Resolve({hc::storage::LocatorKind::Local, File.fileName().toStdString()}, {}).get(); QVERIFY(Entry.HasValue());
        auto Source = std::make_shared<hc::storage::ProviderContentSource>(Provider, Entry.Value());
        QtViewerHost Host(main_, [&] { return hc::storage::MakeNativeMaterializer(Directory.path().toStdString()); });
        QWidget Window;
        QHBoxLayout Row(&Window);
        QTabWidget A, B;
        Row.addWidget(&A); Row.addWidget(&B);
        Window.resize(1120, 480);
        auto* Page = From ? new CViewT : nullptr;
        auto* Surface = Host.CreateSurface(Page ? static_cast<QWidget*>(Page) : &A);
        if (Page) {
            auto* Layout = new QVBoxLayout(Page);
            Layout->addWidget(Surface);
            QVERIFY(From->OpenToolTab(Page, "document") >= 0);
            QTRY_VERIFY(Surface->isVisible());
        } else {
            A.addTab(Surface, "viewer");
            Window.show();
            QVERIFY(QTest::qWaitForWindowExposed(&Window));
            QVERIFY(A.winId() && B.winId());
        }
        Surface->OpenPreview(Source, {{"builtin.hyperviewer", "HyperViewer", Found->second.plugin_, {}}});
        auto* Preview = Surface->findChild<QtPluginViewerSurface*>(); QVERIFY(Preview);
        QTRY_VERIFY_WITH_TIMEOUT(Preview->IsReady(), 30000);
        const auto Native = [&] { return reinterpret_cast<HWND>(quintptr(Preview->Details().child_.toULongLong(nullptr, 16))); };
        const auto Child = Native();
        const auto Id = Preview->Snapshot().id_;
        const auto Handle = Surface->winId();
        DWORD Process = 0;
        QVERIFY(GetWindowThreadProcessId(Child, &Process));
        const auto Record = [&] { return Preview->Details().documentState_["documents"].toArray().at(0).toObject(); };
        if (Page) {
            Surface->Pin();
            QVERIFY(Preview->SendDocument({{"action", "replaceText"}, {"documentId", Record()["documentId"]}, {"text", "HC unsaved"}}).HasValue());
            QTRY_VERIFY(Record()["dirty"].toBool());
        }
        const auto Pixels = [&] {
            return Surface->screen()->grabWindow(WId(quintptr(Child)), 0, 0, 300, 120).toImage();
        };
        QTest::qWait(500);
        const auto Before = Pixels();
        QVERIFY(!Before.isNull());
        QVERIFY(Before != Before.flipped(Qt::Horizontal));
        if (Page) {
            QVERIFY(From->MoveCurrentTabTo(To));
            QVERIFY(To->isAncestorOf(Surface));
        } else {
            A.removeTab(0);
            B.insertTab(0, Surface, "viewer");
        }
        QTest::qWait(500);
        DWORD After = 0;
        QVERIFY(GetWindowThreadProcessId(Native(), &After));
        qInfo() << "viewer pid/page/child" << Process << After << Handle << Surface->winId() << quintptr(Child) << quintptr(Native());
        QCOMPARE(Process, After);
        QCOMPARE(Surface->winId(), Handle);
        QVERIFY(Native() == Child && IsChild(reinterpret_cast<HWND>(Page ? Page->winId() : B.winId()), Child));
        QVERIFY(Preview->IsReady() && Preview->Snapshot().id_ == Id);
        if (Page) {
            QVERIFY(Record()["dirty"].toBool());
            QVERIFY(File.open(QIODevice::ReadOnly)); QCOMPARE(File.readAll(), QByteArray("HC viewer test\r\nSecond line")); File.close();
            QVERIFY(Preview->SendDocument({{"action", "save"}, {"documentId", Record()["documentId"]}}).HasValue());
            QTRY_VERIFY_WITH_TIMEOUT(!Record()["dirty"].toBool(), 15000);
            QVERIFY(File.open(QIODevice::ReadOnly)); QCOMPARE(File.readAll(), QByteArray("HC unsaved")); File.close();
        } else QCOMPARE(Pixels(), Before);
        Surface->Close();
        Host.CloseAll();
        QTRY_VERIFY_WITH_TIMEOUT(Host.IsIdle(), 10000);
        if (Page) QVERIFY(To->CloseToolTab(Page));
    }
