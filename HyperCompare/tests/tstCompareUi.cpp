#include "stdafx.h"
#include "widgets/compareWindow.hpp"
#include "widgets/compareExchange.hpp"
#include "widgets/hexCompareView.hpp"
#include <type_traits>
#include "widgets/compareSettingsDialog.hpp"
#include "widgets/compareCommands.hpp"
#include "widgets/comparePalette.hpp"
#include <QDir>
#include <QTableWidget>
#include "widgets/largeTextView.hpp"
#include "widgets/largeTextMultiView.hpp"
#include "widgets/largeTextSyntax.hpp"
#include "runtime/compareLanguage.hpp"
#include "runtime/sourceWorkerHost.hpp"
#include <SciLexer.h>
#include <QSpinBox>
#include "widgets/guiRequestServer.hpp"
#include "UniqueLibs/productTheme.hpp"
#include "runtime/guiIpc.hpp"
#include "runtime/controllerMemory.hpp"
#include "widgets/mergeController.hpp"
#include "widgets/boundedEditor.hpp"
#include "widgets/chunkGutter.hpp"
#include "widgets/multiPaneAlignment.hpp"
#include <QToolButton>
#include "widgets/scrollSynchronizer.hpp"
#include <fmwidgets/Button.h>
#include <fmwidgets/ErrorPanel.h>
#include "widgets/scintillaPadding.hpp"
#include "widgets/findBar.hpp"
#include <QDockWidget>
#include <QCryptographicHash>
#include "widgets/overviewBar.hpp"
#include "widgets/directoryView.hpp"
#include "widgets/saveRecoveryDialog.hpp"
#include <QProcess>
#include <QProcessEnvironment>
#include "widgets/directoryTreeModel.hpp"
#include "widgets/directoryMergeDialog.hpp"
#include "widgets/semanticView.hpp"
#include "widgets/imageCompareView.hpp"
#include "widgets/archiveCompareView.hpp"
#include "zipFixture.hpp"
#include "docxFixture.hpp"
#include <QPlainTextEdit>
#include <QTextBlock>
#include <QBuffer>
#include <QPainter>
#include <QScrollArea>
#include <QStyledItemDelegate>
#include <QTabWidget>
#include <QTableView>
#include <QPushButton>
#include <QAbstractItemModelTester>
#include <QtTest>
#include <QtMath>
#include <QTemporaryDir>
#include <QFile>
#include <QSettings>
#include <QLockFile>
#include <QDialogButtonBox>
#include <QToolBar>
#include <QWidgetAction>
#include <QLabel>
#include <QTreeWidget>
#include <QAction>
#include <QFileDialog>
#include <QMessageBox>
#include <QTimer>
#include <QMenuBar>
#include <QMenu>
#include <QScrollBar>
#include <QWheelEvent>
#include <QLineEdit>
#include <QComboBox>
#include <QCheckBox>
#include <QInputDialog>
#include <QScreen>
#include <cstdio>
#include <QInputDialog>
#include <QUuid>
#include <fmstyle/ThemeManager.h>
#include <ScintillaEditBase.h>
#include <Windows.h>
#include <psapi.h>

static_assert(!std::is_invocable_v<decltype(&hc::compare::Preferences::Value), hc::compare::Preferences*, const QString&, const QVariant&>);
using namespace hc::compare;
class CompareUiTests final : public QObject
{
    Q_OBJECT
    QTemporaryDir settings_;
    static void write(const QString& Path, const QByteArray& Text)
    { QFile file(Path); QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write(Text), Text.size()); }
    static void recoveryFixture(const QString& Root, QString& Journal)
    {
        write(Root + "/destination.txt", "original\n");
        auto env = QProcessEnvironment::systemEnvironment(); env.insert("HC_SAVE_CRASH_ROOT", Root); env.insert("HC_SAVE_CRASH_PHASE", "2"); env.insert("HC_SAVE_CRASH_JOURNALS", Root + "/journals");
        QProcess child; child.setProcessEnvironment(env);
        child.start(QCoreApplication::applicationDirPath() + "/hc_compare_tests.exe", {"recoveryCrashChild", "-o", Root + "/child.txt,txt"});
        QVERIFY(child.waitForStarted()); QVERIFY(child.waitForFinished(15000)); QCOMPARE(child.exitCode(), 73);
        const auto files = QDir(Root + "/journals").entryList({"*.hcsave"}, QDir::Files); QCOMPARE(files.size(), 1);
        Journal = Root + "/journals/" + files[0]; QVERIFY(!QFileInfo::exists(Root + "/destination.txt"));
    }
    static QByteArray readBytes(const QString& Path)
    { QFile file(Path); if (!file.open(QIODevice::ReadOnly)) return {}; return file.readAll(); }
    static QAction* action(CompareWindow& Window, const QString& Text)
    { for (auto* item : Window.findChildren<QAction*>()) if (item->text() == Text) return item; return nullptr; }
    static QByteArray contents(ScintillaEditBase* Editor)
    {
        QByteArray text(qsizetype(Editor->send(SCI_GETLENGTH)) + 1, '\0');
        Editor->send(SCI_GETTEXT, uptr_t(text.size()), reinterpret_cast<sptr_t>(text.data())); text.chop(1); return text;
    }
    static void setText(ScintillaEditBase& Editor, const std::string& Text)
    {
        Editor.send(SCI_SETCODEPAGE, SC_CP_UTF8); Editor.send(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>(Text.c_str()));
        Editor.send(SCI_EMPTYUNDOBUFFER); Editor.send(SCI_SETSAVEPOINT);
    }
    static QByteArray lines(int Begin, int End, const QByteArray& Prefix = "common")
    {
        QByteArray text;
        for (int i = Begin; i < End; ++i) text += Prefix + QByteArray::number(i) + "\t" + QByteArray(120, 'x') + "\r\n";
        return text;
    }
    static void chooseFile(QAction* Action, const QString& Path)
    {
        // QFileSystemModel fills directories asynchronously. One early accept
        // can be ignored; retry the active dialog and bound the modal wait.
        QTimer timer; int tries = 0;
        QObject::connect(&timer, &QTimer::timeout, &timer, [&] {
            auto* active = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (++tries > 100) { if (active) active->reject(); return; }
            auto* dialog = qobject_cast<QFileDialog*>(active);
            if (!dialog) return;
            dialog->selectFile(Path);
            // selectFile can preserve a focused filename field; enter the path
            // through that field as the user would before accepting the dialog.
            if (auto* name = dialog->findChild<QLineEdit*>("fileNameEdit")) name->setText(QDir::toNativeSeparators(Path));
            QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection);
        });
        timer.start(50); Action->trigger(); timer.stop();
    }
private slots:
    void productDefaultsPreserveStoredValues()
    {
        QTemporaryDir Temp; const auto Previous = qApp->property("compareSettingsDirectory");
        qApp->setProperty("compareSettingsDirectory", Temp.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("compareSettingsDirectory", Previous); });
        const auto Path = Preferences::FileName();
        const auto Fresh = CompareSettings::Load();
        QCOMPARE(Fresh.theme_, QString("product"));
        QCOMPARE(Fresh.fonts_[1].pointSize(), 12); QCOMPARE(Fresh.fonts_[2].pointSize(), 14);
        for (const auto Enabled : Fresh.view_) QVERIFY(Enabled);
        QVERIFY(!QFileInfo::exists(Path));
        Preferences Settings;
        QVERIFY(Settings.SetValue("theme/dark", true));
        QVERIFY(Settings.SetValue("view/overview", false));
        QVERIFY(Settings.SetValue("fonts/text", QFont("Consolas", 17).toString()));
        QVERIFY(Settings.SetValue("extension/unknown", 7));
        auto Stored = CompareSettings::Load();
        QCOMPARE(Stored.theme_, QString("dark")); QVERIFY(!Stored.view_[4]);
        QCOMPARE(Stored.fonts_[2].family(), QString("Consolas")); QCOMPARE(Stored.fonts_[2].pointSize(), 17);
        Stored.shortcuts_["find.open"] = ""; QString Error; QVERIFY2(Stored.Save(Error), qPrintable(Error));
        QFile File(Path); QVERIFY(File.open(QIODevice::ReadOnly)); const auto Before = File.readAll(); File.close();
        const auto Loaded = CompareSettings::Load();
        QVERIFY(CompareKeys("find.open", Loaded.shortcuts_).isEmpty());
        QCOMPARE(Settings.Value("extension/unknown").toInt(), 7);
        QVERIFY(File.open(QIODevice::ReadOnly)); QCOMPARE(File.readAll(), Before);
    }
    void directoryIndependentThreeTreesAndPairTransfer()
    {
        QTemporaryDir dir; Request input; input.mode_ = "directory"; input.file1_ = dir.filePath("first"); input.file2_ = dir.filePath("second"); input.file3_ = dir.filePath("third");
        for (const auto& root : {input.file1_, input.file2_, input.file3_}) { QVERIFY(QDir().mkpath(root + "/sub")); write(root + "/sub/common.txt", root.toUtf8()); } write(input.file3_ + "/third-only.txt", "only third");
        const auto comparison = Execute(input, std::make_shared<std::atomic_bool>(false), false); QVERIFY2(comparison.directoryComplete_, qPrintable(comparison.error_));
        DirectoryView view; view.resize(1700, 850); view.SetComparison(input, comparison); view.show(); auto* first = view.findChild<QTreeView*>("directoryLeftTree"); auto* second = view.findChild<QTreeView*>("directoryRightTree"); auto* third = view.findChild<QTreeView*>("directoryThirdTree"); QVERIFY(third->isVisible()); QCOMPARE(third->model()->columnCount(), 9);
        auto* model = static_cast<DirectoryTreeModel*>(view.findChild<QAbstractItemModel*>("directoryTreeModel")); auto* proxy = qobject_cast<QSortFilterProxyModel*>(third->model()); const auto folder = proxy->mapFromSource(model->ForPath("sub")); QVERIFY(folder.isValid()); third->setCurrentIndex(folder.siblingAtColumn(6)); QVERIFY(first->currentIndex().isValid()); QVERIFY(second->currentIndex().isValid());
        third->setExpanded(folder, false); third->scrollTo(folder.siblingAtColumn(6)); third->setFocus(); QTest::qWait(30); const auto point = third->visualRect(folder.siblingAtColumn(6)).center(); QTest::mouseClick(third->viewport(), Qt::LeftButton, {}, point); QTest::mouseDClick(third->viewport(), Qt::LeftButton, {}, point); QTRY_VERIFY(third->isExpanded(folder)); QVERIFY(first->isExpanded(folder)); QVERIFY(second->isExpanded(folder));
        Request opened; view.open_ = [&](Request Request) { opened = std::move(Request); }; const auto common = proxy->mapFromSource(model->ForPath("sub/common.txt")); third->setCurrentIndex(common.siblingAtColumn(6)); view.OpenCurrent(); QCOMPARE(opened.file3_, input.file3_ + "/sub/common.txt"); QVERIFY(opened.base_.isEmpty());
        const auto only = proxy->mapFromSource(model->ForPath("third-only.txt")); third->setCurrentIndex(only.siblingAtColumn(6)); view.OpenCurrent(); QCOMPARE(opened.file2_, input.file3_ + "/third-only.txt"); QVERIFY(opened.allowMissingInputs_[0]); QVERIFY(!opened.allowMissingInputs_[1]);
        auto* pair = view.findChild<QComboBox*>("directoryPairSelector"); QVERIFY(pair->isVisible()); pair->setCurrentIndex(2); third->setCurrentIndex(common.siblingAtColumn(6)); auto* copy = view.findChild<QPushButton*>("directoryCopyRight"); QVERIFY(copy->isEnabled()); copy->click();
        auto* dialog = dynamic_cast<DirectoryMergeDialog*>(view.findChild<QWidget*>("directoryMergeDialog")); QVERIFY(dialog); QTRY_VERIFY_WITH_TIMEOUT(!dialog->Busy(), 10000); QVERIFY2(dialog->LastResult().error_.isEmpty(), qPrintable(dialog->LastResult().error_)); QCOMPARE(dialog->LastResult().directoryPlan_["output"].toObject()["path"].toString(), input.file3_); QCOMPARE(dialog->LastResult().directoryPlan_["roots"].toArray()[0].toObject()["path"].toString(), input.file2_); dialog->close();
        const auto prefix = QCoreApplication::applicationDirPath() + "/../HyperCompare/directory-three-" + QGuiApplication::platformName(); QVERIFY(view.grab().save(prefix + ".png"));
        view.BeginComparison(input); DirectoryProgress progress; progress.side_ = -2; progress.phase_ = "scan"; DirectoryRow row; row.path_ = "lazy"; row.statuses_[0] = 18; row.sides_[2] = {"lazy", 0, 0, true, true}; progress.rows_.append(row); view.ApplyProgress(progress); const auto lazy = proxy->mapFromSource(model->ForPath("lazy")); QVERIFY(third->model()->hasChildren(lazy)); third->setExpanded(lazy, true); QVERIFY(third->isExpanded(lazy));
        DirectoryRow link; link.path_ = "junction"; link.statuses_[0] = 18; link.sides_[2] = {"junction", 0, 0, true, true, true, std::make_shared<DirectoryLink>(DirectoryLink{{}, "outside"})}; progress.rows_.clear(); progress.rows_.append(link); view.ApplyProgress(progress); const auto junction = proxy->mapFromSource(model->ForPath("junction")); QVERIFY(!third->model()->hasChildren(junction)); view.EndProgress();
    }
    void largeSimultaneousWindowUsesBoundedPages()
    {
        QTemporaryDir dir; Request input; input.mode_ = "merge"; input.memoryMiB_ = 256; input.file1_ = dir.filePath("left.cpp"); input.file2_ = dir.filePath("right.cpp"); input.base_ = dir.filePath("base.cpp"); input.output_ = dir.filePath("result.cpp");
        { QByteArray bytes(17 * 1024 * 1024, 'a'); write(input.file1_, bytes); write(input.base_, bytes); bytes[10] = 'b'; write(input.file2_, bytes); }
        CompareWindow window(input); window.resize(1700, 850); window.show(); QTRY_VERIFY_WITH_TIMEOUT(window.findChild<QWidget*>("largeTextView"), 30000); auto* view = dynamic_cast<LargeTextMultiView*>(window.findChild<QWidget*>("largeTextView")); QVERIFY(view); QTRY_VERIFY_WITH_TIMEOUT(!view->Busy(), 30000);
        for (const auto& name : {"largeTextLeft", "largeTextRight", "largeTextInput1", "largeTextInput2"}) { auto* editor = view->findChild<ScintillaEditBase*>(name); QVERIFY(editor); QCOMPARE(contents(editor).size(), qsizetype(largeTextPageMaximum)); }
        view->findChild<QPushButton*>("largeNextRight")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view->Busy(), 30000); auto* line = view->findChild<QLabel*>("largeStatus"); QVERIFY2(!line->text().contains("Limit"), qPrintable(line->text()));
        view->SaveActive(); QTRY_VERIFY_WITH_TIMEOUT(!view->Busy(), 30000); QCOMPARE(QFileInfo(input.output_).size(), qint64(17 * 1024 * 1024)); QCOMPARE(readBytes(input.output_), readBytes(input.file2_)); window.close();
    }
    void largeSimultaneousMergeAndIndependentViews()
    {
        QTemporaryDir dir; Request request; request.mode_ = "merge"; request.file1_ = dir.filePath("left.cpp"); request.file2_ = dir.filePath("right.cpp"); request.base_ = dir.filePath("base.cpp"); request.output_ = dir.filePath("out.cpp");
        write(request.file1_, "int a = 1;\nint b = 0;\n"); write(request.file2_, "int a = 2;\nint b = 0;\n"); write(request.base_, "int a = 0;\nint b = 0;\n");
        LargeTextMultiView view(request, OpenLargeTextSession(request, {}), nullptr); view.resize(1700, 850); view.show(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000);
        auto* right = view.findChild<ScintillaEditBase*>("largeTextInput1"); auto* base = view.findChild<ScintillaEditBase*>("largeTextInput2"); auto* result = view.findChild<ScintillaEditBase*>("largeTextRight");
        QVERIFY(right); QVERIFY(base); QVERIFY(right->isVisible()); QCOMPARE(contents(right), readBytes(request.file2_)); QCOMPARE(contents(base), readBytes(request.base_)); QVERIFY(right->send(SCI_GETREADONLY)); QVERIFY(!result->send(SCI_GETREADONLY));
        view.findChild<QPushButton*>("largeResolveLeft")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QCOMPARE(contents(result), readBytes(request.file1_));
        const auto at = contents(right).indexOf('2'); right->send(SCI_SETSEL, at, at + 1); view.findChild<QToolButton*>("largeInput1ToResult")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QCOMPARE(contents(result), readBytes(request.file2_));
        QVERIFY(!QFileInfo::exists(request.output_)); view.Undo(false); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QCOMPARE(contents(result), readBytes(request.file1_)); view.Undo(true); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QCOMPARE(contents(result), readBytes(request.file2_));
        result->send(SCI_INSERTTEXT, 0, reinterpret_cast<sptr_t>("// manual\n"));
        view.findChild<QLineEdit*>("largeSearchQuery")->setText("int b"); view.findChild<QComboBox*>("largeSearchScope")->setCurrentIndex(1); view.findChild<QPushButton*>("largeFindNext")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QVERIFY(contents(result).startsWith("// manual\n"));
        view.findChild<QPushButton*>("largeCompleteReview")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); view.SaveActive(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QCOMPARE(readBytes(request.output_), contents(result)); QCOMPARE(readBytes(request.file2_), QByteArray("int a = 2;\nint b = 0;\n"));
        const auto prefix = QCoreApplication::applicationDirPath() + "/../HyperCompare/large-multi-" + QGuiApplication::platformName();
        QVERIFY(view.grab().save(prefix + "-light.png")); view.SetDark(true); view.SetTextFont(QFont("Consolas", 10)); QVERIFY(view.grab().save(prefix + "-dark.png"));
        request.mode_ = "compare"; request.file3_ = request.base_; request.base_.clear(); request.output_.clear(); LargeTextMultiView independent(request, OpenLargeTextSession(request, {}), nullptr); independent.show(); QTRY_VERIFY_WITH_TIMEOUT(!independent.Busy(), 10000);
        auto* third = independent.findChild<ScintillaEditBase*>("largeTextInput2"); QCOMPARE(contents(third), readBytes(request.file3_)); QVERIFY(!independent.CanSave()); auto* mode = independent.findChild<QComboBox*>("largeLayoutMode"); mode->setCurrentIndex(0); QTRY_VERIFY_WITH_TIMEOUT(!independent.Busy(), 10000);
        auto* pairs = independent.findChild<QComboBox*>("largePairSelector"); pairs->setCurrentIndex(1); QTRY_VERIFY_WITH_TIMEOUT(!independent.Busy(), 10000); auto* edited = independent.findChild<ScintillaEditBase*>("largeTextRight"); edited->send(SCI_INSERTTEXT, 0, reinterpret_cast<sptr_t>("edit\n")); mode->setCurrentIndex(1); QTRY_VERIFY_WITH_TIMEOUT(!independent.Busy(), 10000); QCOMPARE(mode->currentIndex(), 1); QVERIFY(contents(third).startsWith("edit\n")); QVERIFY(!independent.CanSave()); QCOMPARE(readBytes(request.file3_), QByteArray("int a = 0;\nint b = 0;\n"));
    }
    void largeTextPagesEditMergeUndoAndSave()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left.txt"); request.file2_ = dir.filePath("right.txt");
        const auto original = lines(0, 2500); auto changed = original; changed.replace("common200\t", "CHANGED200\t");
        write(request.file1_, original); write(request.file2_, changed);
        auto comparison = std::make_shared<LargeTextComparison>(CompareLargeText({ReadLargeText(request.file1_, {}, {}), ReadLargeText(request.file2_, {}, {})}, {}));
        LargeTextView view(request, comparison, nullptr); view.resize(1200, 700); view.show();
        auto* left = view.findChild<ScintillaEditBase*>("largeTextLeft"); auto* right = view.findChild<ScintillaEditBase*>("largeTextRight"); QVERIFY(left); QVERIFY(right);
        QTRY_VERIFY_WITH_TIMEOUT(!view.Busy() && !contents(left).isEmpty(), 10000); QCOMPARE(contents(left), lines(0, 400));
        view.findChild<QPushButton*>("largeMergeRight")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000);
        QVERIFY2(contents(right) == contents(left), qPrintable(view.findChild<QLabel*>("largeStatus")->text())); QCOMPARE(readBytes(request.file2_), changed); QVERIFY(view.Dirty());
        view.findChild<QPushButton*>("largeUndo")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QVERIFY(contents(right) != contents(left));
        view.findChild<QPushButton*>("largeRedo")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QCOMPARE(contents(right), contents(left));
        const QByteArray prefix("header\r\n"); left->send(SCI_INSERTTEXT, 0, reinterpret_cast<sptr_t>(prefix.constData()));
        view.findChild<QPushButton*>("largeApplyPages")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QVERIFY(contents(left).startsWith(prefix));
        view.findChild<QPushButton*>("largeSaveLeft")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QCOMPARE(readBytes(request.file1_), prefix + original);
        view.findChild<QPushButton*>("largeSaveRight")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QCOMPARE(readBytes(request.file2_), original); QVERIFY(!view.Dirty());
        // An external writer after the last save must never be overwritten.
        write(request.file2_, "external"); view.findChild<QPushButton*>("largeSaveRight")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QCOMPARE(readBytes(request.file2_), QByteArray("external"));
    }
    void largeWindowAndLongLinePaging()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left.txt"); request.file2_ = dir.filePath("right.txt");
        const QByteArray text(17 * 1024 * 1024, 'a'); write(request.file1_, text); write(request.file2_, text);
        CompareWindow window(request); window.resize(1200, 700); window.show();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<QWidget*>("largeTextView"), 30000);
        auto* view = dynamic_cast<LargeTextView*>(window.findChild<QWidget*>("largeTextView")); QVERIFY(view);
        auto* left = view->findChild<ScintillaEditBase*>("largeTextLeft"); QTRY_VERIFY_WITH_TIMEOUT(!view->Busy() && !contents(left).isEmpty(), 10000);
        QCOMPARE(contents(left).size(), qsizetype(largeTextPageMaximum));
        view->findChild<QPushButton*>("largeNextLeft")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view->Busy(), 10000);
        left->send(SCI_SETTARGETSTART, 0); left->send(SCI_SETTARGETEND, 1); left->send(SCI_REPLACETARGET, 1, reinterpret_cast<sptr_t>("Z"));
        view->findChild<QPushButton*>("largeApplyPages")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view->Busy(), 30000);
        QVERIFY(contents(left).startsWith("Z"));
        left->setFocus(); QTest::keyClick(left, Qt::Key_S, Qt::ControlModifier); QTRY_VERIFY_WITH_TIMEOUT(!view->Busy(), 30000);
        auto expected = text; expected[qsizetype(largeTextPageMaximum)] = 'Z'; QCOMPARE(readBytes(request.file1_), expected); QCOMPARE(readBytes(request.file2_), text);
        QVERIFY(action(window, QString::fromUtf8("작업 저장..."))->isEnabled()); const auto work = dir.filePath("large.hclarge"); window.SaveWork(work); QTRY_VERIFY_WITH_TIMEOUT(!view->Busy(), 30000); QVERIFY(QFileInfo::exists(work));
        const auto report = dir.filePath("large-report.json"); window.ExportReport(report); QTRY_VERIFY_WITH_TIMEOUT(!view->Busy(), 10000); QCOMPARE(QJsonDocument::fromJson(readBytes(report)).object()["kind"].toString(), QString("HyperCompareLargeReport"));
        action(window, "Dark")->setChecked(false); QTest::qWait(50);
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/large-text-light.png"));
        action(window, "Dark")->setChecked(true); QTest::qWait(50);
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/large-text-dark.png"));
        window.close();
    }
    void largeMergeResultConflictReviewAndSave()
    {
        QTemporaryDir dir; Request request; request.mode_ = "merge"; request.file1_ = dir.filePath("left"); request.file2_ = dir.filePath("right"); request.base_ = dir.filePath("base"); request.output_ = dir.filePath("out");
        write(request.file1_, "keep\nLEFT\nend\n"); write(request.file2_, "keep\nRIGHT\nend\n"); write(request.base_, "keep\nBASE\nend\n");
        LargeTextView view(request, OpenLargeTextSession(request, {}), nullptr); view.resize(1200, 700); view.show();
        QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); auto* source = view.findChild<ScintillaEditBase*>("largeTextLeft"); auto* result = view.findChild<ScintillaEditBase*>("largeTextRight");
        QVERIFY(source->send(SCI_GETREADONLY)); QVERIFY(!result->send(SCI_GETREADONLY)); QVERIFY(view.Dirty());
        view.findChild<QPushButton*>("largeSaveRight")->click(); QVERIFY(!QFileInfo::exists(request.output_));
        view.findChild<QPushButton*>("largeResolveRight")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QCOMPARE(contents(result), QByteArray("keep\nRIGHT\nend\n"));
        view.findChild<QPushButton*>("largeSaveRight")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QCOMPARE(readBytes(request.output_), contents(result)); QVERIFY(!view.Dirty());
        result->send(SCI_INSERTTEXT, 0, reinterpret_cast<sptr_t>("manual\n")); view.findChild<QPushButton*>("largeApplyPages")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000);
        view.findChild<QPushButton*>("largeSaveRight")->click(); QCOMPARE(readBytes(request.output_), QByteArray("keep\nRIGHT\nend\n"));
        view.findChild<QPushButton*>("largeCompleteReview")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000);
        view.findChild<QPushButton*>("largeSaveRight")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QCOMPARE(readBytes(request.output_), QByteArray("manual\nkeep\nRIGHT\nend\n"));
        QCOMPARE(readBytes(request.file1_), QByteArray("keep\nLEFT\nend\n")); QCOMPARE(readBytes(request.file2_), QByteArray("keep\nRIGHT\nend\n"));
        view.findChild<QPushButton*>("largeUndo")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QVERIFY(view.Dirty());
    }
    void largeThreeFilePairSwitchKeepsEdits()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("a"); request.file2_ = dir.filePath("b"); request.file3_ = dir.filePath("c");
        write(request.file1_, "first\n"); write(request.file2_, "second\n"); write(request.file3_, "third\n");
        LargeTextView view(request, OpenLargeTextSession(request, {}), nullptr); view.show(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000);
        auto* pairs = view.findChild<QComboBox*>("largePairSelector"); QVERIFY(pairs); QCOMPARE(pairs->count(), 3); pairs->setCurrentIndex(2); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000);
        auto* right = view.findChild<ScintillaEditBase*>("largeTextRight"); QCOMPARE(contents(right), QByteArray("third\n"));
        right->send(SCI_INSERTTEXT, 0, reinterpret_cast<sptr_t>("EDIT\n")); view.findChild<QPushButton*>("largeApplyPages")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000);
        pairs->setCurrentIndex(1); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QCOMPARE(contents(right), QByteArray("EDIT\nthird\n")); QVERIFY(view.Dirty());
        view.findChild<QPushButton*>("largeSaveRight")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QCOMPARE(readBytes(request.file3_), QByteArray("EDIT\nthird\n")); QVERIFY(!view.Dirty());
    }
    void largeSearchWorkReportAndChunkControls()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left.cpp"); request.file2_ = dir.filePath("right.cpp");
        QByteArray text = "int value() { return 1; }\n"; for (int i = 0; i < 2000; ++i) text += "// line " + QByteArray::number(i) + "\n"; text += "// needle한글\n";
        auto rightText = text; rightText.replace("return 1", "return 2"); write(request.file1_, text); write(request.file2_, rightText);
        LargeTextView view(request, OpenLargeTextSession(request, {}), nullptr); view.resize(1300, 800); view.show(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000);
        auto* left = view.findChild<ScintillaEditBase*>("largeTextLeft"); auto* right = view.findChild<ScintillaEditBase*>("largeTextRight"); QCOMPARE(left->send(SCI_GETSTYLEAT, 0), sptr_t(SCE_C_WORD));
        QTRY_VERIFY(view.findChild<QToolButton*>("chunk1_action0")); auto* copy = view.findChild<QToolButton*>("chunk1_action0"); QVERIFY(copy->isEnabled());
        const auto at = contents(left).indexOf("1"); left->send(SCI_SETSEL, at, at + 1); QTest::qWait(30); copy->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QCOMPARE(contents(left), contents(right)); QCOMPARE(readBytes(request.file2_), rightText);
        right->send(SCI_INSERTTEXT, 0, reinterpret_cast<sptr_t>("// manual\n")); view.findChild<QPushButton*>("largeApplyPages")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000);
        const auto work = dir.filePath("session.hclarge"); view.SaveWork(work); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QVERIFY(QFileInfo::exists(work));
        right->send(SCI_INSERTTEXT, 0, reinterpret_cast<sptr_t>("// NEXT\n")); view.findChild<QPushButton*>("largeApplyPages")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000);
        view.LoadWork(work); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QVERIFY(contents(right).startsWith("// manual\n")); QVERIFY(!contents(right).contains("NEXT"));
        view.findChild<QPushButton*>("largeUndo")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QVERIFY(contents(right).startsWith("// NEXT\n"));
        view.findChild<QPushButton*>("largeRedo")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000);
        const auto report = dir.filePath("report.json"); view.ExportReport(report); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QCOMPARE(QJsonDocument::fromJson(readBytes(report)).object()["kind"].toString(), QString("HyperCompareLargeReport"));
        auto* query = view.findChild<QLineEdit*>("largeSearchQuery"); query->setText(QString::fromUtf8("needle한글")); view.findChild<QPushButton*>("largeFindNext")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000);
        const auto a = left->send(SCI_GETSELECTIONSTART), b = left->send(SCI_GETSELECTIONEND); QCOMPARE(contents(left).mid(a, b - a), QByteArray("needle한글"));
        query->setText("does-not-exist"); view.findChild<QPushButton*>("largeFindNext")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QCOMPARE(left->send(SCI_GETSELECTIONSTART), a); QCOMPARE(left->send(SCI_GETSELECTIONEND), b);
        QCOMPARE(readBytes(request.file1_), text); QCOMPARE(readBytes(request.file2_), rightText);
    }
    void nativeArchiveGuiPasswordAndClose()
    {
        const auto root = qEnvironmentVariable("HC_COMPARE_ARCHIVE_CORPUS"); if (root.isEmpty()) QSKIP("Set HC_COMPARE_ARCHIVE_CORPUS for the encrypted archive GUI acceptance test");
        Request input; input.file1_ = QDir(root).filePath("encrypted.7z"); input.file2_ = input.file1_; QVERIFY(QFileInfo::exists(input.file1_));
        CompareWindow window(input); int prompts = 0; bool closeOnPrompt = false; QTimer driver;
        connect(&driver, &QTimer::timeout, this, [&] { for (auto* widget : QApplication::topLevelWidgets()) if (auto* dialog = qobject_cast<QInputDialog*>(widget); dialog && dialog->isVisible()) { ++prompts; if (closeOnPrompt) { window.CancelRemoteRequest(); dialog->reject(); window.close(); } else { dialog->setTextValue("secret"); dialog->accept(); } } }); driver.start(10);
        window.show(); QTRY_VERIFY_WITH_TIMEOUT(window.findChild<QWidget*>("archiveCompareView"), 20000); QVERIFY(prompts >= 2);
        closeOnPrompt = true; action(window, "다시 비교")->trigger(); QTRY_VERIFY_WITH_TIMEOUT(!window.isVisible(), 10000);
    }
    void largeArchiveListsAndOpensSnapshotMembers()
    {
        QTemporaryDir Dir;
        Request Input;
        Input.file1_ = Dir.filePath("left.zip");
        Input.file2_ = Dir.filePath("right.zip");
        QImage Image(8, 8, QImage::Format_RGB32);
        auto Page = [&](Qt::GlobalColor Color) {
            Image.fill(Color);
            QBuffer Buffer;
            Buffer.open(QIODevice::WriteOnly);
            Image.save(&Buffer, "PNG");
            return Buffer.data();
        };
        const auto LeftPage = Page(Qt::red), RightPage = Page(Qt::blue);
        QByteArray Large(33 * 1024 * 1024, 'a');
        const auto Left = test::StoredZip({{"page.png", LeftPage}, {"large.bin", Large}, {"extra.txt", "left"}});
        write(Input.file1_, Left);
        write(Input.file2_, test::StoredZip({{"large.bin", Large}, {"page.png", RightPage}}));
        const auto Canceled = std::make_shared<std::atomic_bool>(false);
        const auto Result = Execute(Input, Canceled, false);
        QVERIFY2(Result.archive_, qPrintable(Result.error_));
        QCOMPARE(Result.outcome_, "Different");
        QCOMPARE(Result.Json()["inputs"].toArray()[0].toObject()["sha256"].toString().toLatin1(),
            QCryptographicHash::hash(Left, QCryptographicHash::Sha256).toHex());
        ArchiveCompareView View(Input, Result.archive_);
        QVERIFY(!View.CanSave());
        auto* Table = View.findChild<QTableView*>("archiveTable");
        QCOMPARE(Table->model()->rowCount(), 3);
        Table->sortByColumn(0, Qt::AscendingOrder);
        const auto Row = [&](int Index) { return Table->model()->index(Index, 0).data(Qt::UserRole).toJsonObject(); };
        QCOMPARE(Row(0)["state"].toString(), "LeftOnly");
        QCOMPARE(Row(1)["state"].toString(), "Equal");
        QCOMPARE(Row(2)["state"].toString(), "Changed");

        // The opened member must still belong to the comparison the user sees.
        write(Input.file1_, "replaced after comparison");
        Request Child;
        View.open_ = [&](Request Value, QString) { Child = std::move(Value); };
        Table->selectRow(2);
        View.findChild<QPushButton*>("archiveOpen")->click();
        QTRY_VERIFY_WITH_TIMEOUT(!View.Busy(), 20000);
        QVERIFY2(Child.resourceLifetime_, qPrintable(View.findChild<QLabel*>("archiveSummary")->text()));
        QCOMPARE(readBytes(Child.file1_), LeftPage);
        QCOMPARE(readBytes(Child.file2_), RightPage);
        const auto ImageResult = Execute(Child, Canceled, false);
        QCOMPARE(ImageResult.operation_, "compare-image");
        QCOMPARE(ImageResult.extension_["pairs"].toArray()[0].toObject()["differentPixels"].toInteger(), 64);

        Child = {};
        Table->selectRow(1);
        View.OpenCurrent();
        QTRY_VERIFY_WITH_TIMEOUT(!View.Busy(), 20000);
        QVERIFY2(Child.resourceLifetime_, qPrintable(View.findChild<QLabel*>("archiveSummary")->text()));
        QCOMPARE(readBytes(Child.file1_), Large);
        QCOMPARE(readBytes(Child.file2_), Large);
    }
    void nativeArchiveCopyUndoSaveAndNestedOpen()
    {
        try {
        QTemporaryDir dir; Request input; input.file1_ = dir.filePath("left.zip"); input.file2_ = dir.filePath("right.zip");
        const auto left = test::StoredZip({{"a.txt", "LEFT"}}), rightBytes = test::StoredZip({{"a.txt", "RIGHT"}}); write(input.file1_, left); write(input.file2_, rightBytes);
        const auto result = Execute(input, std::make_shared<std::atomic_bool>(false), false); QVERIFY2(result.archive_, qPrintable(result.error_));
        ArchiveCompareView view(input, result.archive_); view.resize(1400, 700); view.show(); auto* table = view.findChild<QTableView*>("archiveTable"); table->selectRow(0);
        view.CopySelected(0); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 20000); QVERIFY(view.Dirty()); QCOMPARE(readBytes(input.file2_), rightBytes);
        QCOMPARE(table->model()->index(0, 0).data(Qt::UserRole).toJsonObject()["state"].toString(), QString("Equal"));
        view.Undo(false); QVERIFY(!view.Dirty()); view.Undo(true); QVERIFY(view.Dirty());
        view.Save(1); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 20000); QVERIFY(!view.Dirty()); QVERIFY(readBytes(input.file2_) != rightBytes);
        bool opened = false; Request child; view.open_ = [&](Request value, QString title) { child = std::move(value); opened = true; QVERIFY(title.contains("읽기 전용")); }; table->selectRow(0); view.OpenCurrent(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy() && opened, 20000); QVERIFY(child.readOnlyInputs_); QCOMPARE(readBytes(child.file1_), QByteArray("LEFT")); QCOMPARE(readBytes(child.file2_), QByteArray("LEFT"));
        table->selectRow(0); view.RemoveSelected(1); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 20000); QVERIFY(view.Dirty()); view.Undo(false); QVERIFY(!view.Dirty());
        write(input.file2_, "external"); table->selectRow(0); view.CopySelected(0); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 20000); view.Save(1); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 20000); QCOMPARE(readBytes(input.file2_), QByteArray("external")); QVERIFY(view.findChild<QLabel*>("archiveSummary")->text().contains("ArchiveInputChanged"));
        } catch (const std::exception& error) { QFAIL(error.what()); }
    }
    void largeSyntaxKeepsPageBoundaryContext()
    {
        QTemporaryDir dir; const auto path = dir.filePath("syntax.txt");
        const QList<QPair<QByteArray, QByteArray>> samples{
            {"cpp", QByteArray(994, ' ') + "return 1;\n/*\n" + QByteArray("comment\n").repeated(900) + "*/\nconst char* s = R\"tag(\n" + QByteArray("raw text\n").repeated(500) + ")tag\";\n"},
            {"python", QByteArray("s = \"\"\"\n") + QByteArray("string\n").repeated(900) + "\"\"\"\nreturn 1\n"},
            {"xml", QByteArray("<!--\n") + QByteArray("comment\n").repeated(900) + "-->\n<node><![CDATA[\n" + QByteArray("text\n").repeated(500) + "]]></node>"},
            {"json", QByteArray("{\"text\":\"") + QByteArray(1100000, 'a') + "\"}"}
        };
        for (const auto& sample : samples) {
            write(path, sample.second); const auto document = IndexLargeText(ReadLargeText(path, {}, {}), {});
            const auto& language = CompareLanguageById(QString::fromLatin1(sample.first));
            std::shared_ptr<LargeTextSyntax> whole, paged;
            QByteArray expected;
            for (std::uint64_t at = 0; at < document.bytes_; at += largeTextPageMaximum) expected += StyleLargeText(document, language, at, std::min(document.bytes_, at + largeTextPageMaximum), whole, {});
            QByteArray actual;
            for (std::uint64_t at = 0; at < document.bytes_; at += 997) actual += StyleLargeText(document, language, at, std::min(document.bytes_, at + 997), paged, {});
            QCOMPARE(actual, expected);
            QCOMPARE(StyleLargeText(document, language, 3, 30, paged, {}), expected.mid(3, 27));
            if (sample.first == "cpp") QCOMPARE(uchar(actual[2000]), uchar(SCE_C_COMMENT));
            if (sample.first == "python") QCOMPARE(uchar(actual[2000]), uchar(SCE_P_TRIPLEDOUBLE));
            if (sample.first == "xml") QCOMPARE(uchar(actual[2000]), uchar(SCE_H_COMMENT));
            std::shared_ptr<LargeTextSyntax> interrupted; Budget limited; int checks = 0;
            limited.memoryCheck_ = [&] { if (++checks == 5) throw Failure("TestInterruptedSyntax"); };
            QVERIFY_EXCEPTION_THROWN(StyleLargeText(document, language, 0, std::min(document.bytes_, largeTextPageMaximum), interrupted, limited), Failure);
            QCOMPARE(StyleLargeText(document, language, 0, 100, interrupted, {}), expected.left(100));
        }
    }
    void largeEditsApplyBeforeNavigationSaveAndRegex()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left.cpp"); request.file2_ = dir.filePath("right.cpp");
        const auto text = QByteArray("/*\n") + QByteArray("comment\n").repeated(900) + "*/\nint value = 42;\n";
        write(request.file1_, text); write(request.file2_, text);
        LargeTextView view(request, OpenLargeTextSession(request, {}), nullptr); view.resize(1500, 900); view.show(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000);
        auto* right = view.findChild<ScintillaEditBase*>("largeTextRight");
        right->send(SCI_INSERTTEXT, 0, reinterpret_cast<sptr_t>("// new\n"));
        view.findChild<QPushButton*>("largeNextRight")->click();
        QTRY_VERIFY_WITH_TIMEOUT(!view.Busy() && !contents(right).contains("// new"), 10000);
        QCOMPARE(right->send(SCI_GETSTYLEAT, 0), sptr_t(SCE_C_COMMENT)); QCOMPARE(readBytes(request.file2_), text);
        right->send(SCI_INSERTTEXT, 0, reinterpret_cast<sptr_t>("EDIT\n"));
        view.findChild<QPushButton*>("largeSaveRight")->click();
        QTRY_VERIFY_WITH_TIMEOUT(readBytes(request.file2_).contains("EDIT\n"), 10000); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000);
        QVERIFY(readBytes(request.file2_).startsWith("// new\n")); QCOMPARE(readBytes(request.file1_), text);
        view.findChild<QComboBox*>("largeSearchScope")->setCurrentIndex(1);
        view.findChild<QCheckBox*>("largeSearchRegex")->setChecked(true); view.findChild<QLineEdit*>("largeSearchQuery")->setText("value\\s*=\\s*\\d+");
        view.findChild<QPushButton*>("largeFindNext")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000);
        const auto first = right->send(SCI_GETSELECTIONSTART), last = right->send(SCI_GETSELECTIONEND); QCOMPARE(contents(right).mid(first, last - first), QByteArray("value = 42"));
        right->send(SCI_SETSEL, 0, 0); view.findChild<QLineEdit*>("largeSearchQuery")->setText("(?=value)|\\z");
        view.findChild<QPushButton*>("largeFindNext")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QVERIFY(contents(right).startsWith("value"));
        view.findChild<QPushButton*>("largeFindNext")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QVERIFY(contents(right).isEmpty());
        view.findChild<QPushButton*>("largeFindPrevious")->click(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QVERIFY(contents(right).startsWith("value"));
    }
    void largeRepeatedEditsStayWithinBudget()
    {
        QTemporaryDir dir; Request input; input.file1_ = dir.filePath("left.txt"); input.file2_ = dir.filePath("right.txt"); input.memoryMiB_ = 256;
        const QByteArray block(64 * 1024, 'a');
        for (const auto& path : {input.file1_, input.file2_}) { QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly)); for (int i = 0; i < 1024; ++i) QCOMPARE(file.write(block), qint64(block.size())); }
        LargeTextView view(input, OpenLargeTextSession(input, {}), nullptr); view.resize(1300, 800); view.show(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000);
        auto* right = view.findChild<ScintillaEditBase*>("largeTextRight"); auto* apply = view.findChild<QPushButton*>("largeApplyPages");
        std::uint64_t peakPrivate = 0; int ticks = 0; QTimer sampler;
        connect(&sampler, &QTimer::timeout, this, [&] { ++ticks; PROCESS_MEMORY_COUNTERS_EX memory{}; memory.cb = sizeof(memory); if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory))) peakPrivate = std::max<std::uint64_t>(peakPrivate, memory.PrivateUsage); }); sampler.start(20);
        QElapsedTimer elapsed; elapsed.start();
        for (int i = 0; i < 40; ++i) {
            const char replacement[2]{char('b' + i % 20), 0}; right->send(SCI_SETTARGETSTART, 0); right->send(SCI_SETTARGETEND, 1); right->send(SCI_REPLACETARGET, 1, reinterpret_cast<sptr_t>(replacement)); apply->click();
            QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QCOMPARE(contents(right)[0], replacement[0]);
        }
        int undos = 0; while (view.CanUndo(false)) { view.Undo(false); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); ++undos; QVERIFY(undos <= 32); }
        QCOMPARE(undos, 32); QVERIFY(ticks > 40); QVERIFY(peakPrivate < 256ull * 1024 * 1024);
        QFile original(input.file2_); QVERIFY(original.open(QIODevice::ReadOnly)); QCOMPARE(original.read(1), QByteArray("a"));
        qInfo("64 MiB edit/Undo acceptance: 40 edits, 32 Undo, %lld ms, %d UI ticks, sampled peak private %llu bytes", elapsed.elapsed(), ticks, peakPrivate);
    }
    void directoryPartialResultsAndPlanGuard()
    {
        Request request; request.file1_ = "D:/left"; request.file2_ = "D:/right"; Result value; value.directoryComplete_ = false;
        const QJsonObject missing{{"present", false}}, folder{{"present", true}, {"directory", true}, {"path", "blocked"}};
        value.entries_ = QJsonArray{
            QJsonObject{{"path", "blocked"}, {"status", "Error"}, {"left", folder}, {"right", folder}, {"errors", QJsonArray{QJsonObject{{"path", "blocked"}, {"error", "win32:5"}}}}},
            QJsonObject{{"path", "blocked/child"}, {"status", "Error"}, {"left", missing}, {"right", QJsonObject{{"present", true}, {"path", "blocked/child"}}}},
            QJsonObject{{"path", "normal"}, {"status", "Different"}, {"left", missing}, {"right", QJsonObject{{"present", true}, {"path", "normal"}}}}};
        DirectoryView view; view.resize(1000, 600); view.SetComparison(request, value); view.show();
        QVERIFY(!view.findChild<QPushButton*>("directoryMergePlan")->isEnabled());
        auto* filter = view.findChild<QComboBox*>("directoryStatusFilter"); QCOMPARE(filter->count(), 5); filter->setCurrentIndex(3);
        auto* tree = view.findChild<QTreeView*>("directoryLeftTree"); QVERIFY(tree); QCOMPARE(tree->model()->rowCount(), 1);
        const auto blocked = tree->model()->index(0, 0); QVERIFY(blocked.data(Qt::ToolTipRole).toString().contains("win32:5"));
        QCOMPARE(tree->model()->index(0, 1, blocked).data().toString(), QString::fromUtf8("비교 불가"));
        value.directoryComplete_ = true; view.SetComparison(request, value); QVERIFY(view.findChild<QPushButton*>("directoryMergePlan")->isEnabled()); view.close();
    }
    void gitSetupPreview()
    {
        CompareWindow window({}); window.resize(1100, 720); window.show();
        auto* setup = window.findChild<QAction*>("openGitSetup"); QVERIFY(setup); setup->trigger();
        auto* dialog = window.findChild<QDialog*>("gitSetupDialog"); QVERIFY(dialog);
        auto* text = dialog->findChild<QPlainTextEdit*>("gitSetupConfig"); QVERIFY(text); QVERIFY(text->isReadOnly());
        QVERIFY(text->toPlainText().contains("-git-tool merge")); QVERIFY(text->toPlainText().contains("trustExitCode = true"));
        QVERIFY(dialog->findChild<QPushButton*>("copyGitSetup"));
        action(window, "Dark")->setChecked(false); QTest::qWait(40); QVERIFY(dialog->grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/git-setup-light.png"));
        action(window, "Dark")->setChecked(true); QTest::qWait(40); QVERIFY(dialog->grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/git-setup-dark.png"));
        dialog->close(); window.close();
    }
    void allPaneAlignmentPreservesEditingAndUndo()
    {
        Preferences{}.SetValue("view/alignAllPanes", true);
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.base_ = dir.filePath("base"); r.output_ = dir.filePath("out");
        write(r.base_, "a\ncommon\nz\n"); write(r.file1_, "left\na\ncommon\nz\n"); write(r.file2_, "a\ncommon\nright\nz\n");
        CompareWindow window(r); window.show(); QTRY_VERIFY(window.findChild<MultiPaneAlignment*>());
        auto* alignment = window.findChild<MultiPaneAlignment*>(); QTRY_VERIFY2(alignment->Ready(), qPrintable(alignment->Error()));
        const auto editors = window.findChildren<ScintillaEditBase*>(); QCOMPARE(editors.size(), 4);
        auto* output = window.findChild<ScintillaEditBase*>("RESULT"); const auto initial = contents(output);
        const auto commonRow = [](ScintillaEditBase* Editor) { return Editor->send(SCI_VISIBLEFROMDOCLINE, Editor->send(SCI_LINEFROMPOSITION, uptr_t(contents(Editor).indexOf("common")))); };
        for (auto* editor : editors) QCOMPARE(commonRow(editor), commonRow(output));
        auto* changes = window.findChild<QTreeWidget*>("compareChanges"); changes->setCurrentItem(changes->topLevelItem(0));
        auto* chooseBase = action(window, QString::fromUtf8("블록 BASE")); QVERIFY(chooseBase); chooseBase->trigger(); QTRY_VERIFY(alignment->Ready());
        QCOMPARE(contents(output), QByteArray("a\ncommon\nright\nz\n"));
        for (auto* editor : editors) QCOMPARE(commonRow(editor), commonRow(output));
        output->send(SCI_UNDO); QTRY_VERIFY(alignment->Ready()); QCOMPARE(contents(output), initial);
        output->send(SCI_INSERTTEXT, 0, reinterpret_cast<sptr_t>("manual\n"));
        QTRY_VERIFY2(alignment->Ready(), qPrintable(alignment->Error()));
        for (auto* editor : editors) QCOMPARE(commonRow(editor), commonRow(output));
        QCOMPARE(contents(output), QByteArray("manual\n") + initial);
        output->send(SCI_UNDO); QTRY_VERIFY(alignment->Ready()); QCOMPARE(contents(output), initial);
        output->send(SCI_REDO); QTRY_VERIFY(alignment->Ready()); QCOMPARE(contents(output), QByteArray("manual\n") + initial);
        output->send(SCI_SETFIRSTVISIBLELINE, 2); QTest::qWait(40);
        for (auto* editor : editors) QCOMPARE(editor->send(SCI_GETFIRSTVISIBLELINE), output->send(SCI_GETFIRSTVISIBLELINE));
        action(window, QString::fromUtf8("전체 패널 표시 줄 정렬"))->setChecked(false);
        QVERIFY(!window.findChild<MultiPaneAlignment*>()); QCOMPARE(contents(output), QByteArray("manual\n") + initial);
        output->send(SCI_UNDO); QCOMPARE(contents(output), initial);
        action(window, QString::fromUtf8("전체 패널 표시 줄 정렬"))->setChecked(true);
        QTRY_VERIFY(window.findChild<MultiPaneAlignment*>()->Ready());
        for (auto* editor : editors) QCOMPARE(commonRow(editor), commonRow(output));
        action(window, "Dark")->setChecked(false); QTest::qWait(40); QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/all-pane-light.png"));
        action(window, "Dark")->setChecked(true); QTest::qWait(40); QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/all-pane-dark.png"));
    }
    void allPaneAlignmentSwitchesComparePair()
    {
        Preferences{}.SetValue("view/alignAllPanes", true);
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("first"); r.file2_ = dir.filePath("second"); r.file3_ = dir.filePath("third");
        write(r.file1_, "common"); write(r.file2_, "prefix\ncommon"); write(r.file3_, "common\nsuffix\n");
        CompareWindow window(r); window.show();
        QTRY_VERIFY(window.findChild<MultiPaneAlignment*>() && window.findChild<MultiPaneAlignment*>()->Ready());
        auto* selector = window.findChild<QComboBox*>("comparePairSelector"); QVERIFY(selector);
        for (int pair : {1, 2, 0})
        {
            selector->setCurrentIndex(pair);
            QTRY_VERIFY(window.findChild<MultiPaneAlignment*>()->Ready());
            const auto editors = window.findChildren<ScintillaEditBase*>(); QCOMPARE(editors.size(), 3);
            sptr_t row = -1;
            for (auto* editor : editors)
            {
                const auto current = editor->send(SCI_VISIBLEFROMDOCLINE, editor->send(SCI_LINEFROMPOSITION, uptr_t(contents(editor).indexOf("common"))));
                if (row < 0) row = current; else QCOMPARE(current, row);
            }
        }
    }
    void allPaneSimilarLinesAfterEditing()
    {
        QWidget host; ScintillaEditBase base(&host), left(&host), right(&host), output(&host);
        const QByteArray a = "head\nalpha_value = 1;\nomega_counter = 2;\ntail\n";
        const QByteArray b = "head\n// left\nalpha_value = 9;\nomega_counter = 8;\ntail\n";
        const QByteArray c = "head\nalpha_value = 3;\n// right\nomega_counter = 4;\ntail\n";
        setText(base, a.toStdString()); setText(left, b.toStdString()); setText(right, c.toStdString()); setText(output, a.toStdString());
        host.resize(800, 400); host.show();
        MultiPaneAlignment alignment({&base, &left, &right, &output}, &host);
        const auto check = [&] {
            for (const auto word : {"alpha", "omega"})
            {
                const auto baseLine = base.send(SCI_LINEFROMPOSITION, a.indexOf(word));
                const auto row = base.send(SCI_VISIBLEFROMDOCLINE, baseLine);
                for (auto* editor : {&left, &right, &output})
                {
                    const auto line = editor->send(SCI_LINEFROMPOSITION, contents(editor).indexOf(word));
                    QCOMPARE(editor->send(SCI_VISIBLEFROMDOCLINE, line), row);
                }
            }
        };
        QTRY_VERIFY(alignment.Ready()); check();
        QCOMPARE(base.send(SCI_VISIBLEFROMDOCLINE, 1), sptr_t(2));
        QCOMPARE(base.send(SCI_VISIBLEFROMDOCLINE, 2), sptr_t(4));
        const QByteArray inserted = "// manual\n";
        output.send(SCI_INSERTTEXT, 5, reinterpret_cast<sptr_t>(inserted.constData()));
        QTRY_VERIFY(alignment.Ready()); check(); QCOMPARE(contents(&output), a.left(5) + inserted + a.mid(5));
        output.send(SCI_UNDO); QTRY_VERIFY(alignment.Ready()); check(); QCOMPARE(contents(&output), a);
        QCOMPARE(contents(&base), a); QCOMPARE(contents(&left), b); QCOMPARE(contents(&right), c);
    }
    void concurrentWindowsMemoryAndCancellation()
    {
        Preferences{}.SetValue("view/alignAllPanes", true);
        QTemporaryDir dir; const auto left = dir.filePath("left.txt"), right = dir.filePath("right.txt"), third = dir.filePath("third.txt");
        const auto original = lines(0, 8000); auto modified = original; modified.replace("common4000", "edited4000");
        write(left, original); write(right, modified); write(third, original);
        std::uint64_t peak = 0; QTimer sampler;
        connect(&sampler, &QTimer::timeout, &sampler, [&] {
            PROCESS_MEMORY_COUNTERS_EX counters{}; counters.cb = sizeof(counters);
            if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters)))
                peak = std::max<std::uint64_t>(peak, counters.PrivateUsage);
        }); sampler.start(10);
        for (int cycle = 0; cycle < 3; ++cycle) {
            std::vector<std::unique_ptr<CompareWindow>> windows;
            for (int i = 0; i < 3; ++i) {
                Request request; request.file1_ = left; request.file2_ = right; request.file3_ = third; request.memoryMiB_ = 512;
                windows.push_back(std::make_unique<CompareWindow>(request)); windows.back()->show();
            }
            if (!cycle) windows.back()->CancelRemoteRequest();
            for (std::size_t i = 0; i < windows.size(); ++i) {
                auto& window = *windows[i];
                if (!cycle && i == 2) { QTRY_COMPARE_WITH_TIMEOUT(window.ExitCode(), 3, 15000); continue; }
                QTRY_VERIFY_WITH_TIMEOUT(window.findChild<MultiPaneAlignment*>() && window.findChild<MultiPaneAlignment*>()->Ready(), 15000);
                QCOMPARE(contents(window.findChild<ScintillaEditBase*>("FILE 1")), original);
                QCOMPARE(contents(window.findChild<ScintillaEditBase*>("FILE 2")), modified);
                QCOMPARE(contents(window.findChild<ScintillaEditBase*>("FILE 3")), original);
            }
            for (auto& window : windows) window->close(); windows.clear(); QCoreApplication::processEvents();
            QCOMPARE(ProcessControllerMemory()->Reserved(), std::uint64_t(0));
            qInfo("Concurrent comparison cycle %d: 3 windows, sampled peak private %llu bytes, reservations returned", cycle + 1, peak);
        }
    }
    void largeConcurrentWindowsAdmission_data()
    {
        QTest::addColumn<int>("memoryMiB");
        QTest::newRow("bounded-admission") << 512;
        QTest::newRow("default-budget") << 2048;
    }
    void largeConcurrentWindowsAdmission()
    {
        QFETCH(int, memoryMiB);
        Preferences{}.SetValue("view/alignAllPanes", true);
        QTemporaryDir dir; const auto left = dir.filePath("left.txt"), right = dir.filePath("right.txt");
        const auto original = lines(0, 80000); auto modified = original; modified.replace("common40000", "edited40000");
        write(left, original); write(right, modified);
        std::uint64_t peak = 0; QTimer sampler;
        connect(&sampler, &QTimer::timeout, &sampler, [&] {
            PROCESS_MEMORY_COUNTERS_EX counters{}; counters.cb = sizeof(counters);
            if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters)))
                peak = std::max<std::uint64_t>(peak, counters.PrivateUsage);
        }); sampler.start(10);
        std::vector<std::unique_ptr<CompareWindow>> windows;
        for (int i = 0; i < 3; ++i) {
            Request r; r.file1_ = left; r.file2_ = right; r.file3_ = left; r.memoryMiB_ = memoryMiB;
            windows.push_back(std::make_unique<CompareWindow>(r)); windows.back()->show();
        }
        int completed = 0, rejected = 0;
        for (auto& window : windows) {
            QTRY_VERIFY_WITH_TIMEOUT((window->findChild<MultiPaneAlignment*>() && (window->findChild<MultiPaneAlignment*>()->Ready() || window->findChild<MultiPaneAlignment*>()->Error() == "ControllerMemoryLimit")) || window->ExitCode() == 2, 30000);
            if (window->ExitCode() == 2) {
                // 코드는 오류 화면의 세부 정보에(상태 줄은 한 줄 요약) — 실패 띠가 없으면 상태 줄 그대로.
                const auto* Banner = window->findChild<fm::ui::ErrorPanel*>("compareError");
                const auto Shown = Banner && Banner->isVisible() ? Banner->detailsSummary() + '\n' + Banner->detailsText() : window->findChild<QLabel*>("compareStatus")->text();
                QVERIFY2(Shown.contains("ControllerMemoryLimit"), qPrintable(Shown)); ++rejected;
            } else {
                QCOMPARE(contents(window->findChild<ScintillaEditBase*>("FILE 1")), original);
                QCOMPARE(contents(window->findChild<ScintillaEditBase*>("FILE 2")), modified);
                if (window->findChild<MultiPaneAlignment*>()->Ready()) ++completed; else ++rejected;
            }
        }
        for (auto& window : windows) window->close(); windows.clear(); QCoreApplication::processEvents();
        QCOMPARE(completed + rejected, 3); QCOMPARE(ProcessControllerMemory()->Reserved(), std::uint64_t(0));
        qInfo("Three large windows under %d MiB: %d completed, %d safely limited, sampled peak private %llu bytes", memoryMiB, completed, rejected, peak);
        if (memoryMiB == 2048) QCOMPARE(completed, 3);
        QCOMPARE(readBytes(left), original); QCOMPARE(readBytes(right), modified);
    }
    void boundedEditorMemoryAndUndo()
    {
        constexpr std::uint64_t mib = 1024 * 1024;
        auto pool = std::make_shared<ControllerMemory>([] { return 100 * mib; });
        QWidget host; BoundedEditor editor(&host, 256, 1024, pool); setText(editor, "seed"); editor.EnableProtection(1024);
        editor.send(SCI_SETSEL, 1, 3); const auto cursor = editor.send(SCI_GETUNDOCURRENT);
        auto occupied = pool->ReserveController(1948 * mib); // default ceiling is 2 GiB outside a request
        QCOMPARE(editor.send(SCI_REPLACESEL, 0, reinterpret_cast<sptr_t>("replacement")), sptr_t(-1));
        QCOMPARE(contents(&editor), QByteArray("seed")); QCOMPARE(editor.send(SCI_GETSELECTIONSTART), sptr_t(1));
        QCOMPARE(editor.send(SCI_GETUNDOCURRENT), cursor);
        QTest::keyClick(&editor, Qt::Key_X); QCOMPARE(contents(&editor), QByteArray("seed"));
        QInputMethodEvent ime; ime.setCommitString(QString::fromUtf8("한글")); QApplication::sendEvent(&editor, &ime);
        QCOMPARE(contents(&editor), QByteArray("seed"));
        QMimeData dragText; dragText.setText("move");
        QDragEnterEvent enter(QPoint(1, 1), Qt::MoveAction, &dragText, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(editor.viewport(), &enter);
        QDropEvent drop(QPointF(1, 1), Qt::MoveAction, &dragText, Qt::LeftButton, Qt::NoModifier);
        drop.acceptProposedAction(); QApplication::sendEvent(editor.viewport(), &drop);
        QVERIFY(!drop.isAccepted()); QCOMPARE(contents(&editor), QByteArray("seed"));
        editor.send(SCI_SETREADONLY, 1);
        QVERIFY_EXCEPTION_THROWN(editor.BeginEdit(4, 4, false, false, true), Failure);
        QCOMPARE(contents(&editor), QByteArray("seed"));
        occupied.reset();
        { const auto refresh = editor.BeginEdit(4, 4, false, false, true); QVERIFY(bool(refresh)); }
        editor.send(SCI_SETREADONLY, 0); editor.send(SCI_SETSEL, 4, 4);
        editor.send(SCI_REPLACESEL, 0, reinterpret_cast<sptr_t>("abc")); QCOMPARE(contents(&editor), QByteArray("seedabc"));
        occupied = pool->ReserveController(1948 * mib);
        QCOMPARE(editor.send(SCI_UNDO), sptr_t(-1)); QCOMPARE(contents(&editor), QByteArray("seedabc"));
        occupied.reset(); editor.send(SCI_UNDO); QCOMPARE(contents(&editor), QByteArray("seed"));
        editor.send(SCI_REDO); QCOMPARE(contents(&editor), QByteArray("seedabc"));
        QCOMPARE(pool->Reserved(), std::uint64_t(0));
    }
    void boundedEditorSizeAndHistoryLimits()
    {
        auto pool = std::make_shared<ControllerMemory>([] { return 100ULL * 1024 * 1024; });
        QWidget host; BoundedEditor editor(&host, 256, 256, pool); setText(editor, "seed"); editor.EnableProtection(512);
        const QByteArray tooLarge(300, 'x');
        QCOMPARE(editor.send(SCI_APPENDTEXT, tooLarge.size(), reinterpret_cast<sptr_t>(tooLarge.constData())), sptr_t(-1));
        QCOMPARE(contents(&editor), QByteArray("seed"));
        const QByteArray first(80, 'a'), next(200, 'b');
        editor.send(SCI_APPENDTEXT, first.size(), reinterpret_cast<sptr_t>(first.constData())); QCOMPARE(contents(&editor), QByteArray("seed") + first);
        // A whole-document replacement fits the document limit but exceeds the retained Undo allowance.
        editor.send(SCI_SETTARGETRANGE, 0, editor.send(SCI_GETLENGTH));
        QCOMPARE(editor.send(SCI_REPLACETARGET, next.size(), reinterpret_cast<sptr_t>(next.constData())), sptr_t(-1));
        QCOMPARE(contents(&editor), QByteArray("seed") + first);
        editor.send(SCI_UNDO); QCOMPARE(contents(&editor), QByteArray("seed"));
        editor.send(SCI_REDO); QCOMPARE(contents(&editor), QByteArray("seed") + first);
        editor.send(SCI_EMPTYUNDOBUFFER); editor.EnableProtection(1024);
        editor.send(SCI_SETTARGETRANGE, 0, editor.send(SCI_GETLENGTH));
        editor.send(SCI_REPLACETARGET, next.size(), reinterpret_cast<sptr_t>(next.constData())); QCOMPARE(contents(&editor), next);
        QCOMPARE(pool->Reserved(), std::uint64_t(0));
    }
    void boundedMergeRejectsBeforeDecisionChange()
    {
        constexpr std::uint64_t mib = 1024 * 1024;
        auto pool = std::make_shared<ControllerMemory>([] { return 100 * mib; });
        QWidget host; BoundedEditor editor(&host, 256, 1024, pool); setText(editor, "left\n"); editor.EnableProtection();
        const std::string left = "left\n", right = "right\n";
        MergeController controller(&editor, std::make_shared<MergePlan>(TwoWayPlan(left, right, Diff(left, right))), &host);
        const auto before = controller.Model().State(); const auto revision = controller.Model().Revision();
        auto occupied = pool->ReserveController(1948 * mib);
        QVERIFY_EXCEPTION_THROWN(controller.ChooseAll(Resolution::Right, "right\n"), Failure);
        QCOMPARE(contents(&editor), QByteArray("left\n")); QCOMPARE(controller.Model().Revision(), revision);
        QCOMPARE(controller.Model().State().size(), before.size());
        for (std::size_t i = 0; i < before.size(); ++i) QCOMPARE(controller.Model().State()[i].resolution_, before[i].resolution_);
        occupied.reset(); controller.ChooseAll(Resolution::Right, "right\n"); QCOMPARE(contents(&editor), QByteArray("right\n"));
        editor.send(SCI_UNDO); QCOMPARE(contents(&editor), QByteArray("left\n")); QCOMPARE(pool->Reserved(), std::uint64_t(0));
    }
    void allPaneMemoryPressurePreservesEditors()
    {
        QWidget host; ScintillaEditBase first(&host), second(&host), third(&host);
        const QByteArray large(2 * 1024 * 1024, 'a');
        setText(first, large.toStdString()); setText(second, "second"); setText(third, "third");
        const auto pool = ProcessControllerMemory(); auto scope = pool->Enter(2048ULL * 1024 * 1024);
        PROCESS_MEMORY_COUNTERS_EX counters{}; counters.cb = sizeof(counters);
        QVERIFY(K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters)));
        QVERIFY(counters.PrivateUsage < 2047ULL * 1024 * 1024);
        auto occupied = pool->ReserveController(2047ULL * 1024 * 1024 - counters.PrivateUsage);
        MultiPaneAlignment alignment({&first, &second, &third}, &host);
        QTRY_COMPARE(alignment.Error(), QString("ControllerMemoryLimit"));
        QVERIFY(!alignment.Ready()); QCOMPARE(contents(&first), large); QCOMPARE(contents(&second), QByteArray("second"));
        occupied.reset(); setText(first, "first"); alignment.Refresh();
        QTRY_VERIFY2(alignment.Ready(), qPrintable(alignment.Error()));
        QCOMPARE(contents(&first), QByteArray("first")); QCOMPARE(contents(&third), QByteArray("third"));
    }
    void allPaneAlignmentEmptyDocuments()
    {
        QWidget host; ScintillaEditBase first(&host), second(&host), third(&host);
        setText(first, ""); setText(second, "insert"); setText(third, ""); host.resize(600, 300); host.show();
        MultiPaneAlignment alignment({&first, &second, &third}, &host);
        QTRY_VERIFY(alignment.Ready()); QCOMPARE(contents(&first), QByteArray{}); QCOMPARE(contents(&second), QByteArray("insert"));
        QTRY_COMPARE(first.send(SCI_VISIBLEFROMDOCLINE, 0), sptr_t(1));
        second.send(SCI_CLEARALL); QTRY_VERIFY(alignment.Ready());
        QCOMPARE(first.send(SCI_VISIBLEFROMDOCLINE, 0), sptr_t(0)); QCOMPARE(third.send(SCI_VISIBLEFROMDOCLINE, 0), sptr_t(0));
    }
    void automaticThreeWayChunksRemainEditable()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.base_ = dir.filePath("base"); r.output_ = dir.filePath("out");
        write(r.base_, "a\nkeep\nz\n"); write(r.file1_, "L\nkeep\nz\n"); write(r.file2_, "a\nkeep\nR\n");
        CompareWindow window(r); window.show(); auto* tree = window.findChild<QTreeWidget*>("compareChanges");
        QTRY_COMPARE(tree->topLevelItemCount(), 2); auto* output = window.findChild<ScintillaEditBase*>("RESULT"); QVERIFY(output);
        QCOMPARE(contents(output), QByteArray("L\nkeep\nR\n")); QVERIFY(action(window, QString::fromUtf8("결과 저장"))->isEnabled());
        QVERIFY(tree->topLevelItem(0)->text(0).contains(QString::fromUtf8("자동 구간")));
        tree->setCurrentItem(tree->topLevelItem(0)); action(window, QString::fromUtf8("블록 BASE"))->trigger();
        QCOMPARE(contents(output), QByteArray("a\nkeep\nR\n"));
        output->send(SCI_UNDO); QCOMPARE(contents(output), QByteArray("L\nkeep\nR\n"));
        output->send(SCI_REDO); QCOMPARE(contents(output), QByteArray("a\nkeep\nR\n"));
        tree->setCurrentItem(tree->topLevelItem(1)); action(window, QString::fromUtf8("블록 LEFT"))->trigger();
        QCOMPARE(contents(output), QByteArray("a\nkeep\nz\n"));
        action(window, QString::fromUtf8("결과 저장"))->trigger(); QTRY_COMPARE(window.ExitCode(), 0); window.close();
    }
    void chunkGutterApplyRemoveUndoAndWork()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left.cpp"); r.file2_ = dir.filePath("right.cpp"); r.output_ = dir.filePath("result.cpp");
        write(r.file1_, "start\nleft\nkeep\nold\nend\n"); write(r.file2_, "start\nright\nkeep\nnew\nend\n");
        CompareWindow window(r); window.show();
        QTRY_COMPARE(window.findChildren<ScintillaEditBase*>().size(), 3);
        auto* output = window.findChild<ScintillaEditBase*>("RESULT"); QVERIFY(output);
        auto* left = window.findChild<ScintillaEditBase*>("LEFT"); auto* right = window.findChild<ScintillaEditBase*>("RIGHT");
        QVERIFY(left->mapTo(&window, QPoint{}).x() < output->mapTo(&window, QPoint{}).x()); QVERIFY(output->mapTo(&window, QPoint{}).x() < right->mapTo(&window, QPoint{}).x());
        auto gutters = window.findChildren<ChunkGutter*>(); QCOMPARE(gutters.size(), 2);
        std::sort(gutters.begin(), gutters.end(), [](auto* A, auto* B) { return A->SourceSide() < B->SourceSide(); });
        QTRY_VERIFY(gutters[1]->findChild<QToolButton*>("chunk1_action0"));
        QTRY_VERIFY(gutters[1]->findChild<QToolButton*>("chunk1_action0")->isVisible());
        QTest::mouseClick(gutters[1]->findChild<QToolButton*>("chunk1_action0"), Qt::LeftButton);
        QCOMPARE(contents(output), QByteArray("start\nright\nkeep\nold\nend\n"));
        QTRY_VERIFY(gutters[0]->findChild<QToolButton*>("chunk2_action1")->isVisible());
        QTest::mouseClick(gutters[0]->findChild<QToolButton*>("chunk2_action1"), Qt::LeftButton);
        QCOMPARE(contents(output), QByteArray("start\nright\nkeep\nend\n"));
        output->send(SCI_UNDO); QCOMPARE(contents(output), QByteArray("start\nright\nkeep\nold\nend\n"));
        output->send(SCI_REDO); QCOMPARE(contents(output), QByteArray("start\nright\nkeep\nend\n"));
        window.SaveWork(dir.filePath("work.hcmerge")); QTRY_VERIFY(QFileInfo::exists(dir.filePath("work.hcmerge")));
        QTRY_VERIFY(action(window, QString::fromUtf8("결과 저장"))->isEnabled());
        output->send(SCI_UNDO); window.LoadWork(dir.filePath("work.hcmerge"));
        QTRY_COMPARE(contents(output), QByteArray("start\nright\nkeep\nend\n"));
        for (auto* editor : {left, output, right}) editor->send(SCI_SETFIRSTVISIBLELINE, 0);
        action(window, "Dark")->setChecked(false); QTest::qWait(50); QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/chunk-light.png"));
        action(window, "Dark")->setChecked(true); QTest::qWait(50); QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/chunk-dark.png"));
        action(window, QString::fromUtf8("결과 저장"))->trigger(); QTRY_COMPARE(window.ExitCode(), 0);
        QFile saved(r.output_); QVERIFY(saved.open(QIODevice::ReadOnly)); QCOMPARE(saved.readAll(), QByteArray("start\nright\nkeep\nend\n")); window.close();
    }
    void chunkGutterVirtualizesAndRejectsStaleChoice()
    {
        QWidget host; host.resize(700, 180); ScintillaEditBase left(&host), right(&host);
        left.setGeometry(0, 0, 300, 180); right.setGeometry(400, 0, 300, 180);
        const auto bytes = lines(0, 10000); setText(left, bytes.toStdString()); setText(right, bytes.toStdString());
        ChunkGutter gutter(&left, &right, 0, &host); gutter.setGeometry(300, 0, 84, 180); host.show();
        std::vector<GutterChunk> chunks;
        for (int line = 0; line < 10000; ++line)
        {
            const auto begin = std::size_t(left.send(SCI_POSITIONFROMLINE, line)); const auto end = std::size_t(left.send(SCI_GETLINEENDPOSITION, line));
            chunks.push_back({std::uint64_t(line + 1), {begin, begin}, {end, end}});
        }
        gutter.SetChunks(chunks, 7); QTest::qWait(40); QVERIFY(gutter.findChildren<QToolButton*>().size() < 100);
        left.send(SCI_SETFIRSTVISIBLELINE, 9000); right.send(SCI_SETFIRSTVISIBLELINE, 9000); gutter.Refresh();
        QTRY_VERIFY(gutter.findChild<QToolButton*>("chunk9001_action0")); QVERIFY(gutter.findChildren<QToolButton*>().size() < 100);
        QFont larger = gutter.font(); larger.setPointSize(20); gutter.setFont(larger);
        QTRY_VERIFY(gutter.findChild<QToolButton*>("chunk9001_action0")->height() >= gutter.fontMetrics().height() + 2);
        const auto edits = Diff("a\n", "b\n", {});
        auto plan = std::make_shared<MergePlan>(TwoWayPlan("a\n", "b\n", edits)); MergeModel model(plan);
        const auto revision = model.Revision(); model.Apply(model.Prepare(1, revision, Resolution::Omit));
        QVERIFY_EXCEPTION_THROWN(model.Prepare(1, revision, Resolution::Right), Failure);
        QCOMPARE(model.State()[0].begin_, model.State()[0].end_);
    }
    void chunkGutterControlsFollowBothEdges()
    {
        QWidget host; host.resize(800, 400); ScintillaEditBase left(&host), right(&host);
        left.setGeometry(0, 0, 320, 400); right.setGeometry(480, 0, 320, 400);
        for (auto* editor : {&left, &right})
        {
            editor->send(SCI_STYLESETFONT, STYLE_DEFAULT, reinterpret_cast<sptr_t>("Consolas"));
            editor->send(SCI_STYLESETSIZE, STYLE_DEFAULT, 12); editor->send(SCI_STYLECLEARALL); editor->send(SCI_SETENDATLASTLINE, 0);
        }
        const auto text = lines(0, 80); setText(left, text.toStdString()); setText(right, text.toStdString());
        ChunkGutter gutter(&left, &right, -1, &host); gutter.setGeometry(320, 0, 100, 400); host.show();
        const auto pos = [](ScintillaEditBase& editor, int line) { return std::size_t(editor.send(SCI_POSITIONFROMLINE, line)); };
        gutter.SetChunks({{1, {pos(left, 2), pos(right, 8)}, {pos(left, 3), pos(right, 9)}}}, 1);
        QTRY_VERIFY(gutter.findChild<QToolButton*>("chunk1_action1"));
        auto* forward = gutter.findChild<QToolButton*>("chunk1_action0"); auto* backward = gutter.findChild<QToolButton*>("chunk1_action1");
        QTRY_VERIFY(forward->isVisible() && backward->isVisible());
        QVERIFY(forward->geometry().right() + 20 < backward->x()); QVERIFY(forward->y() < backward->y());
        QCOMPARE(forward->y(), int(left.send(SCI_POINTYFROMPOSITION, 0, pos(left, 2))));
        QCOMPARE(backward->y(), int(right.send(SCI_POINTYFROMPOSITION, 0, pos(right, 8))));
        QVERIFY(forward->autoRaise()); QCOMPARE(forward->arrowType(), Qt::RightArrow); QCOMPARE(backward->arrowType(), Qt::LeftArrow);
        left.send(SCI_SETFIRSTVISIBLELINE, 30); gutter.Refresh();
        QTest::qWait(50);
        QVERIFY2(!forward->isVisible(), qPrintable(QString("first=%1 y=%2 widgetY=%3").arg(left.send(SCI_GETFIRSTVISIBLELINE)).arg(left.send(SCI_POINTYFROMPOSITION, 0, pos(left, 2))).arg(forward->y()))); QVERIFY(backward->isVisible());
        left.send(SCI_SETFIRSTVISIBLELINE, 0); gutter.Refresh(); QTRY_VERIFY(forward->isVisible());
        QVERIFY(host.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/chunk-edge-layout.png"));
        host.close();
    }
    void chunkGutterEmptyEofAndThreeWay()
    {
        for (int scenario = 0; scenario < 3; ++scenario)
        {
            QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.output_ = dir.filePath("out");
            const auto left = scenario == 0 ? QByteArray{} : scenario == 1 ? QByteArray("keep\n") : QByteArray("keep\nleft");
            const auto right = scenario == 0 ? QString::fromUtf8("가").toUtf8() : scenario == 1 ? QByteArray("keep\ninsert") : QByteArray("keep\nright");
            write(r.file1_, left); write(r.file2_, right);
            if (scenario == 2) { r.base_ = dir.filePath("base"); write(r.base_, "keep\nbase"); }
            CompareWindow window(r); window.show();
            QTRY_VERIFY(window.findChild<ScintillaEditBase*>("RESULT")); auto* output = window.findChild<ScintillaEditBase*>("RESULT");
            action(window, QString::fromUtf8("왼쪽·오른쪽 표시 줄 정렬"))->setChecked(true);
            if (scenario == 0)
            {
                auto* rightEditor = window.findChild<ScintillaEditBase*>("RIGHT"); QVERIFY(rightEditor);
                QCOMPARE(rightEditor->send(SCI_GETFIRSTVISIBLELINE), sptr_t(0));
            }
            auto gutters = window.findChildren<ChunkGutter*>(); QCOMPARE(gutters.size(), 2);
            std::sort(gutters.begin(), gutters.end(), [](auto* A, auto* B) { return A->SourceSide() < B->SourceSide(); });
            QTRY_VERIFY(gutters[1]->findChild<QToolButton*>("chunk1_action0"));
            auto* take = gutters[1]->findChild<QToolButton*>("chunk1_action0");
            QTRY_VERIFY(take->isVisible());
            take->setFocus(); QTest::keyClick(take, Qt::Key_Space); QCOMPARE(contents(output), right);
            QTRY_VERIFY(gutters[1]->findChild<QToolButton*>("chunk1_action1")->isVisible());
            QTest::mouseClick(gutters[1]->findChild<QToolButton*>("chunk1_action1"), Qt::LeftButton);
            QCOMPARE(contents(output), scenario == 0 ? QByteArray{} : QByteArray("keep\n"));
            output->send(SCI_UNDO); QCOMPARE(contents(output), right);
            action(window, QString::fromUtf8("결과 저장"))->trigger(); QTRY_COMPARE(window.ExitCode(), 0); window.close();
        }
    }
    void compareGutterAppliesInPlaceAndSavesEachFile()
    {
        Preferences{}.SetValue("view/alignSourceRows", true);
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right");
        write(r.file1_, "A\nkeep\nleft\n"); write(r.file2_, "B\nkeep\nright\n");
        CompareWindow window(r); window.show(); QTRY_VERIFY(window.findChild<ChunkGutter*>());
        auto* left = window.findChild<ScintillaEditBase*>("FILE 1"); auto* right = window.findChild<ScintillaEditBase*>("FILE 2");
        auto* tree = window.findChild<QTreeWidget*>("compareChanges"); QTRY_COMPARE(tree->topLevelItemCount(), 2);
        int dialogs = 0; QTimer guard; connect(&guard, &QTimer::timeout, &guard, [&] { if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) { ++dialogs; dialog->reject(); } }); guard.start(10);
        auto* gutter = window.findChild<ChunkGutter*>(); QTRY_VERIFY(gutter->findChild<QToolButton*>("chunk1_action0")->isVisible());
        QTest::mouseClick(gutter->findChild<QToolButton*>("chunk1_action0"), Qt::LeftButton);
        QCOMPARE(contents(right), QByteArray("A\nkeep\nright\n")); QCOMPARE(dialogs, 0); QVERIFY(!window.findChild<ScintillaEditBase*>("RESULT"));
        QFile originalRight(r.file2_); QVERIFY(originalRight.open(QIODevice::ReadOnly)); QCOMPARE(originalRight.readAll(), QByteArray("B\nkeep\nright\n")); originalRight.close();
        QTRY_COMPARE(tree->topLevelItemCount(), 1); QTRY_VERIFY(gutter->findChild<QToolButton*>("chunk1_action1")->isVisible());
        action(window, "Dark")->setChecked(false); QTest::qWait(40); QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/input-edit-pending-light.png"));
        action(window, "Dark")->setChecked(true); QTest::qWait(40); QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/input-edit-pending-dark.png"));
        QTest::mouseClick(gutter->findChild<QToolButton*>("chunk1_action1"), Qt::LeftButton);
        QCOMPARE(contents(left), QByteArray("A\nkeep\nright\n")); QTRY_COMPARE(tree->topLevelItemCount(), 0); QCOMPARE(dialogs, 0); guard.stop();
        action(window, QString::fromUtf8("실행 취소"))->trigger(); QCOMPARE(contents(left), QByteArray("A\nkeep\nleft\n"));
        action(window, QString::fromUtf8("다시 실행"))->trigger(); QCOMPARE(contents(left), QByteArray("A\nkeep\nright\n"));
        auto* saveRight = window.findChild<QAction*>("saveInput2"); auto* saveLeft = window.findChild<QAction*>("saveInput1");
        QVERIFY(saveRight->isEnabled()); saveRight->trigger(); QTRY_VERIFY(!right->send(SCI_GETMODIFY));
        QVERIFY(originalRight.open(QIODevice::ReadOnly)); QCOMPARE(originalRight.readAll(), QByteArray("A\nkeep\nright\n")); originalRight.close();
        QVERIFY(left->send(SCI_GETMODIFY)); QTRY_VERIFY(saveLeft->isEnabled()); saveLeft->trigger(); QTRY_VERIFY(!left->send(SCI_GETMODIFY));
        QTRY_COMPARE(window.ExitCode(), 0); QCOMPARE(window.findChildren<ScintillaEditBase*>().size(), 2);
        action(window, "Dark")->setChecked(false); QTest::qWait(40); QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/input-edit-light.png"));
        action(window, "Dark")->setChecked(true); QTest::qWait(40); QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/input-edit-dark.png")); window.close();
    }
    void selectedChunkRange_data()
    {
        QTest::addColumn<QByteArray>("source"); QTest::addColumn<QByteArray>("target");
        QTest::addColumn<int>("begin"); QTest::addColumn<int>("end"); QTest::addColumn<QByteArray>("expected");
        QTest::newRow("middle-line") << QByteArray("head\nA0\nA1\nA2\ntail\n") << QByteArray("head\nB0\nB1\nB2\nB3\ntail\n") << 8 << 11 << QByteArray("head\nB0\nA1\nB2\nB3\ntail\n");
        QTest::newRow("unicode-characters") << QString("prefix 가나 suffix\n").toUtf8() << QByteArray("prefix XY suffix\n") << 7 << 13 << QString("prefix 가나 suffix\n").toUtf8();
        QTest::newRow("partial-text") << QByteArray("AAA selected ZZZ\n") << QByteArray("BBB oldvalue YYY\n") << 4 << 12 << QByteArray("BBB selected YYY\n");
        QTest::newRow("empty-target") << QByteArray("first\nsecond\nthird\n") << QByteArray{} << 6 << 13 << QByteArray("second\n");
        QTest::newRow("unequal-eof") << QByteArray("A0\nA1\nA2") << QByteArray("B0\nB1\nB2\nB3") << 6 << 8 << QByteArray("B0\nB1\nA2\nB3");
        QTest::newRow("crlf") << QByteArray("A0\r\nA1\r\nA2\r\n") << QByteArray("B0\r\nB1\r\nB2\r\n") << 4 << 8 << QByteArray("B0\r\nA1\r\nB2\r\n");
    }
    void selectedChunkRange()
    {
        QFETCH(QByteArray, source); QFETCH(QByteArray, target); QFETCH(int, begin); QFETCH(int, end); QFETCH(QByteArray, expected);
        for (bool reverse : {false, true})
        {
            QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right");
            write(r.file1_, reverse ? target : source); write(r.file2_, reverse ? source : target);
            CompareWindow window(r); window.resize(1300, 800); window.show();
            QTRY_VERIFY(window.findChild<ScintillaEditBase*>("FILE 2"));
            auto* from = window.findChild<ScintillaEditBase*>(reverse ? "FILE 2" : "FILE 1");
            auto* to = window.findChild<ScintillaEditBase*>(reverse ? "FILE 1" : "FILE 2");
            auto* gutter = window.findChild<ChunkGutter*>(); QVERIFY(gutter);
            from->send(SCI_SETSEL, end, begin); from->setFocus();
            const auto buttonName = QString("chunk1_action%1").arg(reverse ? 1 : 0);
            QTRY_VERIFY(gutter->findChild<QToolButton*>(buttonName) && gutter->findChild<QToolButton*>(buttonName)->isVisible());
            QTRY_VERIFY(gutter->findChild<QToolButton*>(buttonName)->toolTip().contains("선택한 텍스트"));
            QTest::mouseClick(gutter->findChild<QToolButton*>(buttonName), Qt::LeftButton);
            QCOMPARE(contents(to), expected); QCOMPARE(contents(from), source);
            QCOMPARE(readBytes(reverse ? r.file1_ : r.file2_), target); QVERIFY(!QApplication::activeModalWidget());
            to->send(SCI_UNDO); QCOMPARE(contents(to), target); to->send(SCI_REDO); QCOMPARE(contents(to), expected);
            to->send(SCI_UNDO); QTRY_VERIFY(!to->send(SCI_GETMODIFY)); window.close();
        }
    }
    void similarLineSelectionPreservesTargetInsertions()
    {
        Preferences{}.SetValue("view/alignSourceRows", true);
        const QByteArray a = "head\nalpha_value = 1;\nomega_counter = 2;\ntail\n";
        const QByteArray b = "head\n// new log\nalpha_value = 9;\n// keep inserted\nomega_counter = 8;\ntail\n";
        for (bool reverse : {false, true}) for (int selection = 0; selection < 3; ++selection)
        {
            QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right");
            write(r.file1_, reverse ? b : a); write(r.file2_, reverse ? a : b);
            CompareWindow window(r); window.resize(1300, 800); window.show();
            QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("FILE 2"), 10000);
            auto* from = window.findChild<ScintillaEditBase*>(reverse ? "FILE 2" : "FILE 1");
            auto* to = window.findChild<ScintillaEditBase*>(reverse ? "FILE 1" : "FILE 2");
            QCOMPARE(from->send(SCI_VISIBLEFROMDOCLINE, 1), to->send(SCI_VISIBLEFROMDOCLINE, 2));
            QCOMPARE(from->send(SCI_VISIBLEFROMDOCLINE, 2), to->send(SCI_VISIBLEFROMDOCLINE, 4));
            QByteArray expected = b; const auto digit = a.indexOf('1');
            if (selection == 0) { from->send(SCI_SETSEL, digit, digit + 1); expected.replace("alpha_value = 9", "alpha_value = 1"); }
            else if (selection == 1) { from->send(SCI_SETSEL, 5, a.indexOf("tail")); expected.replace("alpha_value = 9", "alpha_value = 1"); expected.replace("omega_counter = 8", "omega_counter = 2"); }
            else { from->send(SCI_SETSEL, 5, 5); expected = a; } // No selection still replaces the whole chunk.
            auto* gutter = window.findChild<ChunkGutter*>(); const auto buttonName = QString("chunk1_action%1").arg(reverse ? 1 : 0);
            QTRY_VERIFY(gutter->findChild<QToolButton*>(buttonName) && gutter->findChild<QToolButton*>(buttonName)->isVisible());
            QTest::mouseClick(gutter->findChild<QToolButton*>(buttonName), Qt::LeftButton); QCOMPARE(contents(to), expected);
            QCOMPARE(contents(from), a); QCOMPARE(readBytes(reverse ? r.file1_ : r.file2_), b);
            to->send(SCI_UNDO); QCOMPARE(contents(to), b); QTRY_VERIFY(!action(window, "취소")->isEnabled());
            if (!reverse && selection == 0)
            {
                // Exercise synchronous painting before the deferred chunk refresh.
                QVERIFY(!window.grab().isNull());
                QTRY_COMPARE(from->send(SCI_VISIBLEFROMDOCLINE, 1), to->send(SCI_VISIBLEFROMDOCLINE, 2));
                QTRY_VERIFY(gutter->findChild<QToolButton*>(buttonName)->isVisible());
                QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/similar-lines.png"));
            }
            window.close();
        }
    }
    void threeFileSelectedRangeUsesSharedRows()
    {
        Preferences{}.SetValue("view/alignAllPanes", true);
        const QByteArray a = "head\nalpha_value = 1;\nomega_counter = 2;\ntail\n";
        const QByteArray b = "head\n// new log\nalpha_value = 9;\n// keep inserted\nomega_counter = 8;\ntail\n";
        const std::array<std::array<int, 2>, 3> pairs{{{0, 1}, {0, 2}, {1, 2}}};
        for (int pairIndex = 0; pairIndex < 3; ++pairIndex) for (bool reverse : {false, true}) for (int selection = 0; selection < 3; ++selection)
        {
            QTemporaryDir dir; Request r; r.file1_ = dir.filePath("one"); r.file2_ = dir.filePath("two"); r.file3_ = dir.filePath("three");
            const auto fromIndex = pairs[pairIndex][reverse ? 1 : 0], toIndex = pairs[pairIndex][reverse ? 0 : 1];
            const std::array<QString, 3> paths{r.file1_, r.file2_, r.file3_};
            for (int i = 0; i < 3; ++i) write(paths[i], i == toIndex ? b : a);
            CompareWindow window(r); window.resize(1400, 800); window.show();
            QTRY_VERIFY(window.findChild<ScintillaEditBase*>("FILE 3"));
            window.findChild<QComboBox*>("comparePairSelector")->setCurrentIndex(pairIndex);
            QTRY_VERIFY(window.findChild<MultiPaneAlignment*>() && window.findChild<MultiPaneAlignment*>()->Ready());
            auto* from = window.findChild<ScintillaEditBase*>(QString("FILE %1").arg(fromIndex + 1));
            auto* to = window.findChild<ScintillaEditBase*>(QString("FILE %1").arg(toIndex + 1));
            QCOMPARE(from->send(SCI_VISIBLEFROMDOCLINE, 1), to->send(SCI_VISIBLEFROMDOCLINE, 2));
            QCOMPARE(from->send(SCI_INDICATORVALUEAT, sourceDifferenceIndicator, a.indexOf("alpha")), sptr_t(0));
            QCOMPARE(from->send(SCI_INDICATORVALUEAT, sourceDifferenceIndicator, a.indexOf('1')), sptr_t(1));
            QCOMPARE(to->send(SCI_INDICATORVALUEAT, sourceDifferenceIndicator, b.indexOf('9')), sptr_t(1));
            QByteArray expected = b;
            if (selection == 0) { const auto digit = a.indexOf('1'); from->send(SCI_SETSEL, digit, digit + 1); expected.replace("alpha_value = 9", "alpha_value = 1"); }
            else if (selection == 1) { from->send(SCI_SETSEL, 5, a.indexOf("tail")); expected.replace("alpha_value = 9", "alpha_value = 1"); expected.replace("omega_counter = 8", "omega_counter = 2"); }
            else { from->send(SCI_SETSEL, 5, 5); expected = a; }
            auto* gutter = window.findChild<ChunkGutter*>(); const auto name = QString("chunk1_action%1").arg(reverse ? 1 : 0);
            QTRY_VERIFY(gutter->findChild<QToolButton*>(name) && gutter->findChild<QToolButton*>(name)->isVisible());
            if (selection == 0)
            {
                auto* alignment = window.findChild<MultiPaneAlignment*>(); alignment->Refresh(); QVERIFY(!alignment->Ready());
                QCOMPARE(from->send(SCI_INDICATORVALUEAT, sourceDifferenceIndicator, a.indexOf('1')), sptr_t(0));
                gutter->findChild<QToolButton*>(name)->click(); QCOMPARE(contents(to), b);
                QTRY_VERIFY(alignment->Ready());
                QTRY_VERIFY(gutter->findChild<QToolButton*>(name)->isVisible());
            }
            QTest::mouseClick(gutter->findChild<QToolButton*>(name), Qt::LeftButton);
            QCOMPARE(contents(to), expected); QCOMPARE(contents(from), a); QCOMPARE(readBytes(paths[toIndex]), b);
            QCOMPARE(contents(window.findChild<ScintillaEditBase*>(QString("FILE %1").arg(4 - fromIndex - toIndex))), a);
            to->send(SCI_UNDO); QCOMPARE(contents(to), b);
            to->send(SCI_REDO); QCOMPARE(contents(to), expected);
            to->send(SCI_UNDO); QCOMPARE(contents(to), b);
            QTRY_VERIFY(window.findChild<MultiPaneAlignment*>() && window.findChild<MultiPaneAlignment*>()->Ready());
            window.close();
        }
    }
    void selectedChunkRejectsUnrelatedAndRectangle()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right");
        write(r.file1_, "A\nkeep\nC\n"); write(r.file2_, "B\nkeep\nD\n");
        CompareWindow window(r); window.show(); QTRY_VERIFY(window.findChild<ScintillaEditBase*>("FILE 2"));
        auto* source = window.findChild<ScintillaEditBase*>("FILE 1"); auto* target = window.findChild<ScintillaEditBase*>("FILE 2");
        auto* gutter = window.findChild<ChunkGutter*>(); source->send(SCI_SETSEL, 0, 2);
        QTRY_VERIFY(gutter->findChild<QToolButton*>("chunk2_action0"));
        QTRY_VERIFY(!gutter->findChild<QToolButton*>("chunk2_action0")->isEnabled());
        source->send(SCI_SETSEL, 0, 1); source->send(SCI_SETSELECTIONMODE, SC_SEL_RECTANGLE);
        QVERIFY(source->send(SCI_SELECTIONISRECTANGLE));
        QTRY_VERIFY(!gutter->findChild<QToolButton*>("chunk1_action0")->isEnabled());
        QCOMPARE(contents(target), QByteArray("B\nkeep\nD\n"));
        source->send(SCI_SETSELECTIONMODE, SC_SEL_STREAM); source->send(SCI_SETSEL, 0, 0);
        QTRY_VERIFY(gutter->findChild<QToolButton*>("chunk1_action0")->isEnabled());
        QTest::mouseClick(gutter->findChild<QToolButton*>("chunk1_action0"), Qt::LeftButton);
        QCOMPARE(contents(target), QByteArray("A\nkeep\nD\n")); target->send(SCI_UNDO); window.close();
    }
    void selectedResultRangesPreserveInsertionsAndHistory()
    {
        Preferences{}.SetValue("view/alignAllPanes", true);
        for (int side : {0, 1})
        {
            const QByteArray a = "alpha_value = 1;\nomega_counter = 2;\n";
            const QByteArray b = "// keep leading\nalpha_value = 9;\n// keep middle\nomega_counter = 8;\n";
            QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.base_ = dir.filePath("base"); r.output_ = dir.filePath("out");
            write(r.file1_, side ? b : a); write(r.file2_, side ? a : b); write(r.base_, "alpha_value = 3;\nomega_counter = 4;\n");
            CompareWindow window(r); window.show(); QTRY_VERIFY(window.findChild<ScintillaEditBase*>("RESULT"));
            auto* output = window.findChild<ScintillaEditBase*>("RESULT"); auto* source = window.findChild<ScintillaEditBase*>(side ? "RIGHT" : "LEFT");
            MergeController* controller = nullptr; for (auto* object : window.findChildren<QObject*>()) if (auto* value = dynamic_cast<MergeController*>(object)) controller = value;
            QVERIFY(controller); QCOMPARE(controller->Model().State().size(), std::size_t(1));
            const auto initial = contents(output); const auto state = controller->Model().State().front();
            controller->ReplaceRange(1, controller->Model().Revision(), state.begin_, state.end_, b);
            QTRY_VERIFY(window.findChild<MultiPaneAlignment*>()->Ready());
            auto* base = window.findChild<ScintillaEditBase*>("BASE"); QVERIFY(base);
            QCOMPARE(base->send(SCI_INDICATORVALUEAT, sourceDifferenceIndicator, contents(base).indexOf('3')), sptr_t(1));
            QCOMPARE(output->send(SCI_INDICATORVALUEAT, sourceDifferenceIndicator, contents(output).indexOf('9')), sptr_t(1));
            QCOMPARE(output->send(SCI_INDICATORVALUEAT, sourceDifferenceIndicator, contents(output).indexOf("alpha")), sptr_t(0));
            const auto before = contents(output); const auto states = controller->Model().State();
            QVERIFY(before.contains("// keep middle"));
            const auto revision = controller->Model().Revision();
            QVERIFY_EXCEPTION_THROWN(controller->ReplaceRanges(1, revision, {{2, 4, "x"}, {3, 5, "y"}}), Failure);
            QCOMPARE(contents(output), before); QVERIFY(controller->Model().State() == states);
            source->send(SCI_SETSEL, 0, a.size()); ChunkGutter* gutter = nullptr;
            for (auto* value : window.findChildren<ChunkGutter*>()) if (value->SourceSide() == side) gutter = value;
            QVERIFY(gutter); QTRY_VERIFY(gutter->findChild<QToolButton*>("chunk1_action0") && gutter->findChild<QToolButton*>("chunk1_action0")->isVisible());
            QTest::mouseClick(gutter->findChild<QToolButton*>("chunk1_action0"), Qt::LeftButton);
            auto expected = before; expected.replace("alpha_value = 9", "alpha_value = 1"); expected.replace("omega_counter = 8", "omega_counter = 2");
            QCOMPARE(contents(output), expected); QCOMPARE(controller->Model().UnresolvedCount(), std::size_t(1));
            output->send(SCI_UNDO); QCOMPARE(contents(output), before); QVERIFY(controller->Model().State() == states);
            output->send(SCI_REDO); QCOMPARE(contents(output), expected); QCOMPARE(controller->Model().UnresolvedCount(), std::size_t(1));
            QVERIFY(!QFileInfo::exists(r.output_));
            output->send(SCI_UNDO); output->send(SCI_UNDO); QCOMPARE(contents(output), initial);
            action(window, QString::fromUtf8("전체 수동 완료"))->trigger(); action(window, QString::fromUtf8("결과 저장"))->trigger();
            QTRY_COMPARE(window.ExitCode(), 0); window.close();
        }
    }
    void selectedThreeWayRangeKeepsConflictAndUndo()
    {
        for (int side : {0, 1})
        {
            QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.base_ = dir.filePath("base"); r.output_ = dir.filePath("out");
            write(r.file1_, "L0\nL1\nL2\n"); write(r.file2_, "R0\nR1\nR2\n"); write(r.base_, "B0\nB1\nB2\n");
            CompareWindow window(r); window.show(); QTRY_VERIFY(window.findChild<ScintillaEditBase*>("RESULT"));
            auto* output = window.findChild<ScintillaEditBase*>("RESULT"); auto* source = window.findChild<ScintillaEditBase*>(side ? "RIGHT" : "LEFT");
            const auto initial = contents(output); auto expected = initial; expected.replace(3, 3, side ? "R1\n" : "L1\n");
            MergeController* controller = nullptr; for (auto* object : window.findChildren<QObject*>()) if (auto* value = dynamic_cast<MergeController*>(object)) controller = value;
            QVERIFY(controller); const auto states = controller->Model().State();
            source->send(SCI_SETSEL, 3, 6); ChunkGutter* gutter = nullptr;
            for (auto* value : window.findChildren<ChunkGutter*>()) if (value->SourceSide() == side) gutter = value;
            QVERIFY(gutter); QTRY_VERIFY(gutter->findChild<QToolButton*>("chunk1_action0"));
            QTest::mouseClick(gutter->findChild<QToolButton*>("chunk1_action0"), Qt::LeftButton);
            QCOMPARE(contents(output), expected); QCOMPARE(controller->Model().UnresolvedCount(), std::size_t(1));
            QVERIFY(!QFileInfo::exists(r.output_)); output->send(SCI_UNDO); QCOMPARE(contents(output), initial); QVERIFY(controller->Model().State() == states);
            output->send(SCI_REDO); QCOMPARE(contents(output), expected); QCOMPARE(controller->Model().UnresolvedCount(), std::size_t(1));
            output->send(SCI_UNDO); action(window, QString::fromUtf8("전체 수동 완료"))->trigger();
            action(window, QString::fromUtf8("결과 저장"))->trigger(); QTRY_COMPARE(window.ExitCode(), 0); window.close();
        }
    }
    void compareInputExternalChangeAndPendingUndo()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right");
        write(r.file1_, "a\n"); write(r.file2_, "b\n"); CompareWindow window(r); window.show();
        QTRY_VERIFY(window.findChild<ScintillaEditBase*>("FILE 1")); auto* left = window.findChild<ScintillaEditBase*>("FILE 1");
        left->send(SCI_INSERTTEXT, 0, reinterpret_cast<sptr_t>("manual\n")); left->send(SCI_UNDO); left->send(SCI_REDO);
        QCOMPARE(contents(left), QByteArray("manual\na\n"));
        action(window, QString::fromUtf8("다시 비교"))->trigger(); QCOMPARE(contents(left), QByteArray("manual\na\n")); QVERIFY(left->send(SCI_CANUNDO));
        write(r.file1_, "external\n"); window.findChild<QAction*>("saveInput1")->trigger();
        QTRY_VERIFY(window.findChild<QLabel*>("compareStatus")->text().contains(QString::fromUtf8("저장 실패")));
        QCOMPARE(contents(left), QByteArray("manual\na\n")); QVERIFY(left->send(SCI_GETMODIFY));
        QFile disk(r.file1_); QVERIFY(disk.open(QIODevice::ReadOnly)); QCOMPARE(disk.readAll(), QByteArray("external\n")); disk.close();
        left->send(SCI_UNDO); QTRY_VERIFY(!left->send(SCI_GETMODIFY)); window.close();
    }
    void compareThreeFileEditingKeepsPairAndBuffers()
    {
        Preferences{}.SetValue("view/alignAllPanes", true);
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("a"); r.file2_ = dir.filePath("b"); r.file3_ = dir.filePath("c");
        write(r.file1_, "a\n"); write(r.file2_, "b\n"); write(r.file3_, "c\n"); CompareWindow window(r); window.show();
        QTRY_COMPARE(window.findChildren<ScintillaEditBase*>().size(), 3);
        auto* selector = window.findChild<QComboBox*>("comparePairSelector"); QTRY_VERIFY(selector->isEnabled()); selector->setCurrentIndex(2);
        auto* gutter = window.findChild<ChunkGutter*>(); QTRY_VERIFY(gutter->findChild<QToolButton*>("chunk1_action0"));
        QTest::mouseClick(gutter->findChild<QToolButton*>("chunk1_action0"), Qt::LeftButton);
        auto* third = window.findChild<ScintillaEditBase*>("FILE 3"); QCOMPARE(contents(third), QByteArray("b\n")); QTRY_VERIFY(selector->isEnabled());
        selector->setCurrentIndex(1); QCOMPARE(contents(third), QByteArray("b\n")); QVERIFY(third->send(SCI_CANUNDO));
        third->send(SCI_UNDO); QTRY_VERIFY(!third->send(SCI_GETMODIFY)); window.close();
    }
    void reviewSessionBookmarksAndStructure()
    {
        QTemporaryDir Temp; Request Input;
        Input.file1_ = Temp.filePath("a.cpp"); Input.file2_ = Temp.filePath("b.cpp"); Input.file3_ = Temp.filePath("c.cpp");
        write(Input.file1_, "int Price(){\nreturn 3;\n}\nint Tax(){return 2;}\nint Total(){return 7;}\n");
        write(Input.file2_, "int Tax(){return 2;}\nint Total(){return 7;}\nint Price(){\nreturn 4;\n}\n");
        write(Input.file3_, "int Third(){return 8;}\n");
        CompareWindow Window(Input); Window.show(); Window.activateWindow();
        auto* Left = Window.findChild<ScintillaEditBase*>("FILE 1");
        QTRY_VERIFY_WITH_TIMEOUT((Left = Window.findChild<ScintillaEditBase*>("FILE 1")) != nullptr, 10000);
        QTRY_COMPARE(Window.ExitCode(), 1);
        Left->setFocus(); QTRY_VERIFY(Left->hasFocus());
        Left->send(SCI_GOTOLINE, 1);
        Window.findChild<QAction*>("reviewBookmark0")->trigger();
        QVERIFY(Left->send(SCI_MARKERGET, 1) & (1 << 16));
        Left->send(SCI_GOTOLINE, 3);
        Window.findChild<QAction*>("reviewBookmark1")->trigger();
        QCOMPARE(Left->send(SCI_LINEFROMPOSITION, Left->send(SCI_GETCURRENTPOS)), 1);
        auto* Compact = Window.findChild<QAction*>("compactPair"); Compact->setChecked(true);
        QVERIFY(!Window.findChild<ScintillaEditBase*>("FILE 3")->isVisible());
        Compact->setChecked(false);
        bool Reviewed = false;
        QTimer::singleShot(0, &Window, [&] {
            auto* Dialog = Window.findChild<QDialog*>("textReview"); QVERIFY(Dialog);
            QTimer::singleShot(0, Dialog, &QDialog::accept);
            auto* Tree = Dialog->findChild<QTreeWidget*>("reviewFunctions"); QVERIFY(Tree->isVisible());
            const auto Items = Tree->findItems("Price", Qt::MatchRecursive | Qt::MatchExactly);
            QCOMPARE(Items.size(), 1); Tree->setCurrentItem(Items.first());
            auto* Table = Dialog->findChild<QTableView*>("reviewRows");
            QCOMPARE(Table->model()->rowCount(), 3);
            QCOMPARE(Table->model()->index(0, 0).data().toInt(), 1);
            QCOMPARE(Table->model()->index(0, 2).data().toInt(), 3);
            Dialog->findChild<QPushButton*>("reviewFold")->click(); QCOMPARE(Table->model()->rowCount(), 1);
            Reviewed = true;
        });
        Window.findChild<QAction*>("openReview")->trigger(); QVERIFY(Reviewed);
        const auto Session = Window.ReviewSession();
        const auto Json = QJsonDocument(Session).toJson();
        QVERIFY(!Json.contains("Price") && !Json.contains("password") && !Json.contains("return 3"));
        write(Input.file1_, "int newValue(){return 9;}\n");
        auto* Reopened = CompareWindow::OpenReviewSession(Session);
        QTRY_VERIFY_WITH_TIMEOUT(Reopened->findChild<QLabel*>("compareStatus")->text().contains("원본 변경"), 10000);
        QVERIFY(Reopened->findChild<ScintillaEditBase*>("FILE 1")->send(SCI_GETREADONLY));
        Reopened->close();
    }
    void reviewContextAndRules()
    {
        QTemporaryDir Temp; Request Input;
        Input.file1_ = Temp.filePath("a.cpp"); Input.file2_ = Temp.filePath("b.cpp");
        const QByteArray Before = "0\n1\n2\n3\n4\n5\n6\n7\n8\n9\n";
        write(Input.file1_, Before + "int A = 1; // old\n\"a // b\"\n" + Before);
        write(Input.file2_, Before + "INT a=1;// new\r\n\"a // c\"\n" + Before);
        CompareWindow Window(Input); Window.show(); Window.activateWindow();
        QTRY_COMPARE(Window.ExitCode(), 1);
        auto* Left = Window.findChild<ScintillaEditBase*>("FILE 1"); QVERIFY(Left);
        Left->send(SCI_SETSEL, 1, 8);
        const auto Original = contents(Left);
        auto* Open = Window.findChild<QAction*>("openReview"); QVERIFY(Open);
        bool Visited = false;
        QTimer::singleShot(0, &Window, [&] {
            auto* Dialog = Window.findChild<QDialog*>("textReview"); QVERIFY(Dialog);
            QTimer::singleShot(0, Dialog, &QDialog::accept);
            auto* Table = Dialog->findChild<QTableView*>("reviewRows"); QVERIFY(Table);
            auto* Mode = Dialog->findChild<QComboBox*>("reviewMode"); Mode->setCurrentIndex(2);
            QCOMPARE(Table->model()->rowCount(), 10);
            QVERIFY(Table->model()->index(0, 1).data().toString().contains("7줄"));
            Table->doubleClicked(Table->model()->index(0, 1)); QCOMPARE(Table->model()->rowCount(), 16);
            for (int I = 0; I < 4; ++I) Dialog->findChild<QCheckBox*>(QString("reviewRule%1").arg(I))->setChecked(true);
            QVERIFY(Dialog->findChild<QLabel*>("reviewSummary")->text().contains("원본 차이 2줄 · 규칙 적용 1줄"));
            Mode->setCurrentIndex(1); QCOMPARE(Table->model()->rowCount(), 3);
            Mode->setCurrentIndex(0); QCOMPARE(Table->model()->rowCount(), 22);
            Visited = true;
        });
        Open->trigger(); QVERIFY(Visited);
        QCOMPARE(Left->send(SCI_GETSELECTIONEND), 8); QCOMPARE(contents(Left), Original);
        QVERIFY(!Left->send(SCI_CANUNDO)); QCOMPARE(Window.ExitCode(), 1);
    }
    void reviewExchangeAndSheet()
    {
        const std::array Text{QByteArray("id,qty\n1,3\n2,7\n"), QByteArray("id,qty\n2,7\n1,4\n")};
        const auto Sheet = CompareSheet(Text, ',', true, 0);
        QCOMPARE(Sheet.moved_, 2); QCOMPARE(Sheet.changed_.size(), 1);
        QCOMPARE(Sheet.rows_[0][2], "3 → 4");
        const auto Invalid = CompareSheet({QByteArray("a\t\"x\ny\"\na\tq\n\tz\n"), QByteArray("a\tv\n")}, '\t', false, 0);
        QCOMPARE(Invalid.multiline_, 1); QCOMPARE(Invalid.invalid_, 4);
        QVERIFY_EXCEPTION_THROWN(CompareSheet({QByteArray("\"a"), QByteArray("b")}, ',', false, 0), Failure);
        const auto Patch = UnifiedPatch({QByteArray("same\r\nold"), QString("same\r\n한글\n").toUtf8()}, {{1, 2, 1, 2}});
        QCOMPARE(Patch, QString("--- a/input\n+++ b/input\n@@ -1,2 +1,2 @@\n same\r\n-old\n\\ No newline at end of file\n+한글\n").toUtf8());
        QTemporaryDir Temp; Request Input; Input.mode_ = "directory";
        Input.file1_ = Temp.filePath("secretA"); Input.file2_ = Temp.filePath("secretB");
        QVERIFY(QDir().mkpath(Input.file1_)); QVERIFY(QDir().mkpath(Input.file2_));
        write(Input.file1_ + "/한&글.csv", "private body"); write(Input.file1_ + "/skip.tmp", "excluded");
        Input.directory_.exclude_ = {"*.tmp"};
        const auto Value = Execute(Input, std::make_shared<std::atomic_bool>(false), false);
        QVERIFY(Value.directories_); QCOMPARE(Value.directories_->at(0).excluded_, 1);
        const auto Html = OfflineReport(Value, 0);
        QVERIFY(Html.contains("<details>")); QVERIFY(Html.contains("한&amp;글.csv"));
        QVERIFY(!Html.contains("secretA") && !Html.contains("private body") && !Html.contains("skip.tmp"));
        const auto Snapshot = CaptureReviewSnapshot(Value.directories_->at(0), Input.directory_, {});
        QCOMPARE(Snapshot["files"].toObject()["한&글.csv"].toObject()["sha256"].toString().size(), 64);
        QVERIFY(!QJsonDocument(Snapshot).toJson().contains("private body"));
        auto Next = Snapshot; Next["files"] = QJsonObject{};
        QVERIFY(CompareReviewSnapshots(Snapshot, Next).contains("제거"));
    }
    void reviewMetadataAndPlan()
    {
        QTemporaryDir Temp; Request Input; Input.mode_ = "directory";
        Input.file1_ = Temp.filePath("L"); Input.file2_ = Temp.filePath("R");
        const auto Out = Temp.filePath("O"); QVERIFY(QDir().mkpath(Out)); write(Out + "/obsolete", "old");
        for (const auto& Root : {Input.file1_, Input.file2_}) {
            QVERIFY(QDir().mkpath(Root)); const auto Path = Root + "/a";
            write(Path, QByteArray(23, Root == Input.file1_ ? 'a' : 'b'));
            QFile File(Path); QVERIFY(File.open(QIODevice::ReadWrite));
            QVERIFY(File.setFileTime(QDateTime::fromSecsSinceEpoch(1700000000), QFileDevice::FileModificationTime));
        }
        Input.directory_.level_ = "metadata";
        CompareWindow Window(Input); Window.show();
        auto* Tree = Window.findChild<QTreeView*>("directoryLeftTree");
        QTRY_COMPARE(Window.ExitCode(), 0);
        QTRY_VERIFY(Window.findChild<QMessageBox*>()); Window.findChild<QMessageBox*>()->accept();
        QVERIFY(Tree->model()->index(0, 1).data().toString().contains("내용 미확인"));
        Tree->setCurrentIndex(Tree->model()->index(0, 0));
        Window.findChild<QPushButton*>("directoryVerify")->click(); QTRY_COMPARE(Window.ExitCode(), 1);
        QVERIFY(Tree->currentIndex().isValid());
        Input.directory_.level_ = "bytes"; Input.takeAll_ = "left";
        const auto Value = Execute(Input, std::make_shared<std::atomic_bool>(false), false);
        DirectoryMergeDialog Dialog(Input, Value); Dialog.Prepare(Out, true, true);
        QTRY_VERIFY(!Dialog.Busy());
        const auto Summary = Dialog.findChild<QLabel*>("planSummary")->text();
        QVERIFY2(Summary.contains("23 B") && Summary.contains("삭제 1"), qPrintable(Summary));
        Dialog.findChild<QPushButton*>("planDeletes")->click();
        auto* Table = Dialog.findChild<QTableView*>("directoryPlanTable");
        QVERIFY(Table->isRowHidden(0) != Table->isRowHidden(1));
        Dialog.findChild<QLineEdit*>("directoryOutput")->clear();
        QVERIFY(Dialog.findChild<QLabel*>("planSummary")->text().isEmpty());
    }
    void reviewUnresolvedNavigation()
    {
        QTemporaryDir Temp; Request Input; Input.mode_ = "merge";
        Input.file1_ = Temp.filePath("left"); Input.file2_ = Temp.filePath("right"); Input.output_ = Temp.filePath("out");
        QByteArray L, R;
        for (int I = 0; I < 10; ++I) {
            L += "left" + QByteArray::number(I) + "\n";
            R += "right" + QByteArray::number(I) + "\n";
            const auto Same = "same" + QByteArray::number(I) + "\n"; L += Same; R += Same;
        }
        write(Input.file1_, L); write(Input.file2_, R);
        CompareWindow Window(Input); Window.show();
        auto* Tree = Window.findChild<QTreeWidget*>("compareChanges");
        QTRY_COMPARE(Tree->topLevelItemCount(), 10);
        auto* Next = Window.findChild<QAction*>("nextUnresolved"); QVERIFY(Next);
        for (int I = 0; I < 8; ++I) {
            Tree->setCurrentItem(Tree->topLevelItem(I));
            action(Window, "블록 RIGHT")->trigger();
        }
        QVERIFY(Next->text().contains("(2)"));
        Tree->setCurrentItem(Tree->topLevelItem(7));
        for (int I : {8, 9, 8}) { Next->trigger(); QCOMPARE(Tree->currentItem(), Tree->topLevelItem(I)); }
        QVERIFY(!action(Window, "결과 저장")->isEnabled());
        QVERIFY(Window.findChild<QLabel*>("compareStatus")->text().contains("저장 차단"));
    }
    void encodingRecoveryAndFormatOnly()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left.txt"); r.file2_ = dir.filePath("right.txt");
        write(r.file1_, QByteArray::fromHex("b0a10a")); write(r.file2_, QString::fromUtf8("가\n").toUtf8());
        CompareWindow window(r); window.show();
        auto* cp949 = window.findChild<QAction*>("encoding1_CP949"); QVERIFY(cp949);
        QTRY_VERIFY(cp949->isEnabled()); QTRY_COMPARE(window.ExitCode(), 0);
        QVERIFY(window.findChild<QLabel*>("compareStatus")->text().contains("바이트 다름"));
        cp949->trigger(); QTRY_COMPARE(window.ExitCode(), 0);
        auto* left = window.findChild<ScintillaEditBase*>("FILE 1"); QVERIFY(left);
        QCOMPARE(contents(left), QString::fromUtf8("가\n").toUtf8());
        QVERIFY(window.findChild<QLabel*>("format_FILE 1")->text().contains("CP949"));
        QVERIFY(window.findChild<QLabel*>("compareStatus")->text().contains(QString::fromUtf8("내용 동일")));
        window.close();
    }
    void guiRequestIsolation()
    {
        QTemporaryDir dir; write(dir.filePath("a.txt"), "a"); write(dir.filePath("b.txt"), "b");
        const auto endpoint = "hc-test-" + QUuid::createUuid().toString(QUuid::Id128); GuiRequestServer server, duplicate;
        QVERIFY(server.Listen(endpoint)); QVERIFY(!duplicate.Listen(endpoint)); QLocalSocket first, second;
        const QString token(32, 'a');
        for (auto* socket : {&first, &second})
        {
            socket->connectToServer(endpoint); QTRY_COMPARE(socket->state(), QLocalSocket::ConnectedState);
            socket->write(GuiFrame({{"version", 1}, {"token", token}, {"wait", true}, {"arguments", QJsonArray{"app", "-gui", "-file1", dir.filePath("a.txt"), "-file2", dir.filePath(socket == &first ? "b.txt" : "a.txt")}}}));
            socket->flush(); QTRY_VERIFY(socket->canReadLine()); QCOMPARE(QJsonDocument::fromJson(socket->readLine()).object()["kind"].toString(), QString("accepted"));
        }
        CompareWindow* different = nullptr; CompareWindow* same = nullptr;
        for (auto* widget : QApplication::topLevelWidgets()) if (auto* window = dynamic_cast<CompareWindow*>(widget))
            (window->windowTitle().endsWith("b.txt") ? different : same) = window;
        QVERIFY(different); QVERIFY(same); QTRY_COMPARE(different->ExitCode(), 1); QTRY_COMPARE(same->ExitCode(), 0);
        QVERIFY(!action(*different, QString::fromUtf8("파일 열기"))->isEnabled());
        different->close(); QTRY_VERIFY(first.canReadLine()); QCOMPARE(QJsonDocument::fromJson(first.readLine()).object()["exitCode"].toInt(), 1);
        QVERIFY(same->isVisible()); QVERIFY(!second.canReadLine()); same->close(); QTRY_VERIFY(second.canReadLine());
        QCOMPARE(QJsonDocument::fromJson(second.readLine()).object()["exitCode"].toInt(), 0);
    }
    void guiRequestDisconnectPreservesResult()
    {
        QTemporaryDir dir; write(dir.filePath("a.txt"), "a"); write(dir.filePath("b.txt"), "b");
        const auto endpoint = "hc-test-" + QUuid::createUuid().toString(QUuid::Id128); GuiRequestServer server; QVERIFY(server.Listen(endpoint));
        QLocalSocket socket; socket.connectToServer(endpoint); QTRY_COMPARE(socket.state(), QLocalSocket::ConnectedState);
        socket.write(GuiFrame({{"version", 1}, {"token", QString(32, 'b')}, {"wait", true}, {"arguments", QJsonArray{"app", "-gui", "-mode", "merge", "-file1", dir.filePath("a.txt"), "-file2", dir.filePath("b.txt"), "-output", dir.filePath("out.txt")}}}));
        socket.flush(); QTRY_VERIFY(socket.canReadLine()); socket.readLine(); CompareWindow* window = nullptr;
        for (auto* widget : QApplication::topLevelWidgets()) if (auto* candidate = dynamic_cast<CompareWindow*>(widget)) window = candidate;
        QVERIFY(window); QTRY_VERIFY(window->findChild<ScintillaEditBase*>("RESULT"));
        action(*window, QString::fromUtf8("오른쪽 전체 선택"))->trigger(); auto* output = window->findChild<ScintillaEditBase*>("RESULT"); QCOMPARE(contents(output), QByteArray("b"));
        socket.abort(); QTest::qWait(50); QVERIFY(window->isVisible()); QCOMPARE(contents(output), QByteArray("b")); QCOMPARE(window->ExitCode(), 3);
        action(*window, QString::fromUtf8("결과 저장"))->trigger(); QTRY_COMPARE(window->ExitCode(), 0); window->close();
    }
    void guiRequestProtocolBounds()
    {
        const auto endpoint = "hc-test-" + QUuid::createUuid().toString(QUuid::Id128); GuiRequestServer server; QVERIFY(server.Listen(endpoint));
        for (const auto& data : {QByteArray(guiMessageLimit + 1, 'a'), QByteArray("{\"version\":2}\n"), QByteArray("{}\n{}\n")})
        {
            QLocalSocket socket; socket.connectToServer(endpoint); QTRY_COMPARE(socket.state(), QLocalSocket::ConnectedState);
            socket.write(data); socket.flush(); QTRY_VERIFY(socket.state() == QLocalSocket::UnconnectedState || socket.canReadLine());
            if (socket.canReadLine()) QCOMPARE(QJsonDocument::fromJson(socket.readLine()).object()["kind"].toString(), QString("error"));
        }
    }
    void syntaxStylesPerLanguage()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left.py"); request.file2_ = dir.filePath("right.cpp");
        const QByteArray python = "@staticmethod\ndef run(value):\n    total = int(value) + 42\n    name = 'single'\n    text = f\"{name}!\"\n    return \"\"\"doc\"\"\"\n";
        const QByteArray cpp = "#include <string>\nint def = 1;\nstd::string s = \"a\\n\";\nreturn 7;\n";
        write(request.file1_, python); write(request.file2_, cpp);
        CompareWindow window(request); window.show();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("FILE 2"), 10000); QTRY_VERIFY_WITH_TIMEOUT(!action(window, "취소")->isEnabled(), 10000);
        auto* left = window.findChild<ScintillaEditBase*>("FILE 1"); auto* right = window.findChild<ScintillaEditBase*>("FILE 2");
        left->send(SCI_COLOURISE, 0, -1); right->send(SCI_COLOURISE, 0, -1);
        const auto style = [](ScintillaEditBase* Editor, const QByteArray& Text, const QByteArray& Token) { return int(Editor->send(SCI_GETSTYLEAT, Text.indexOf(Token))); };
        // Python keywords and strings were styled as C++ comments before the language table.
        QCOMPARE(style(left, python, "def"), SCE_P_WORD); QCOMPARE(style(left, python, "return"), SCE_P_WORD);
        QCOMPARE(style(left, python, "int("), SCE_P_WORD2); QCOMPARE(style(left, python, "42"), SCE_P_NUMBER);
        QCOMPARE(style(left, python, "'single'"), SCE_P_CHARACTER); QCOMPARE(style(left, python, "f\""), SCE_P_FSTRING);
        QCOMPARE(style(left, python, "\"\"\"doc"), SCE_P_TRIPLEDOUBLE); QCOMPARE(style(left, python, "@static"), SCE_P_DECORATOR);
        QCOMPARE(style(left, python, "run"), SCE_P_DEFNAME);
        QCOMPARE(style(right, cpp, "#include"), SCE_C_PREPROCESSOR); QCOMPARE(style(right, cpp, "int"), SCE_C_WORD);
        QCOMPARE(style(right, cpp, "def"), SCE_C_IDENTIFIER); QCOMPARE(style(right, cpp, "string s"), SCE_C_WORD2);
        QCOMPARE(style(right, cpp, "\\n"), SCE_C_ESCAPESEQUENCE); QCOMPARE(style(right, cpp, "7"), SCE_C_NUMBER);
        QVERIFY(window.findChild<QLabel*>("format_FILE 1")->text().contains(QString::fromUtf8("Python (자동)")));
        QVERIFY(window.findChild<QLabel*>("format_FILE 2")->text().contains(QString::fromUtf8("C++ (자동)")));
        window.close();
    }
    void syntaxColorsPerRole()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("a.py"); request.file2_ = dir.filePath("b.cpp");
        write(request.file1_, "x = 1 # c\n"); write(request.file2_, "#if 0\nint x = 1;\n#endif\n");
        const auto rgb = [](const QColor& Color) { return sptr_t(Color.red() | (Color.green() << 8) | (Color.blue() << 16)); };
        for (const bool dark : {false, true})
        {
            request.theme_ = dark ? "dark" : "light"; CompareWindow window(request); window.show();
            QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("FILE 2"), 10000); QTRY_VERIFY_WITH_TIMEOUT(!action(window, "취소")->isEnabled(), 10000);
            auto* python = window.findChild<ScintillaEditBase*>("FILE 1"); auto* cpp = window.findChild<ScintillaEditBase*>("FILE 2");
            for (const auto& [style, role] : CompareSyntaxStyles(SCLEX_PYTHON)) QCOMPARE(python->send(SCI_STYLEGETFORE, style), rgb(CompareColor(CompareSyntaxRoleId(role), dark)));
            for (const auto& [style, role] : CompareSyntaxStyles(SCLEX_CPP)) QCOMPARE(cpp->send(SCI_STYLEGETFORE, style), rgb(CompareColor(CompareSyntaxRoleId(role), dark)));
            QCOMPARE(cpp->send(SCI_STYLEGETFORE, SCE_C_WORD | 0x40), rgb(CompareColor("syntaxInactive", dark)));
            QVERIFY(python->send(SCI_STYLEGETFORE, SCE_P_NUMBER) != python->send(SCI_STYLEGETFORE, SCE_P_COMMENTLINE));
            cpp->send(SCI_COLOURISE, 0, -1); QCOMPARE(int(cpp->send(SCI_GETSTYLEAT, 6)), SCE_C_WORD | 0x40);
            window.close();
        }
    }
    // An editor and the large-text IDocument share lexer configuration, so a file
    // styles byte-identically at either size.
    void syntaxNormalLargeParity()
    {
        QTemporaryDir dir;
        const QByteArray cppBlock = "/* block\n comment */\n#include <map>\n#if 0\nint off() { return 0; }\n#endif\nnamespace n {\nstd::string make(const char* p) {\n"
            "    auto raw = R\"tag(raw \"text\"\n)tag\";\n    return std::string(p) + \"\\t\" + raw; // line\n}\n}\nint value = 0x1F + 3.5e2;\n";
        const QByteArray pythonBlock = "@decorator\ndef make(value: int) -> str:\n    \"\"\"Doc.\"\"\"\n    name = f\"{value!r:>10}\"\n    return 'x' + name  # note\n\nclass Box:\n    match = 1\n";
        for (const auto& [name, block] : {std::pair{QString("parity.cpp"), cppBlock}, std::pair{QString("parity.py"), pythonBlock}})
        {
            const auto text = block.repeated(200); const auto path = dir.filePath(name); write(path, text);
            Request request; request.file1_ = path; request.file2_ = path; CompareWindow window(request); window.show();
            QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("FILE 1"), 10000); QTRY_VERIFY_WITH_TIMEOUT(!action(window, "취소")->isEnabled(), 10000);
            auto* editor = window.findChild<ScintillaEditBase*>("FILE 1"); editor->send(SCI_COLOURISE, 0, -1);
            QByteArray normal(text.size(), '\0'); for (qsizetype i = 0; i < text.size(); ++i) normal[i] = char(editor->send(SCI_GETSTYLEAT, i));
            const auto document = IndexLargeText(ReadLargeText(path, {}, {}), {}); std::shared_ptr<LargeTextSyntax> cache;
            QCOMPARE(StyleLargeText(document, DetectCompareLanguage(path), 0, document.bytes_, cache, {}), normal);
            window.close();
        }
    }
    void syntaxColorSettingsAndContrast()
    {
        auto& theme = fm::style::ThemeManager::instance(); const auto tone = theme.darkTone();
        for (const auto value : {fm::style::ThemeManager::DarkTone::Gray, fm::style::ThemeManager::DarkTone::Navy})
        {
            theme.setDarkTone(value);
            for (const bool dark : {false, true}) for (const auto& role : CompareColorRoles())
            {
                if (!role.id_.startsWith("syntax")) continue;
                for (const auto* back : {"background", "modifiedBg", "addedBg", "removedBg", "conflictBg"})
                {
                    const auto ratio = CompareContrast(CompareColor(role.id_, dark), CompareColor(back, dark));
                    QVERIFY2(ratio >= (role.id_ == "syntaxInactive" ? 3.0 : 4.5), qPrintable(QString("%1 on %2 dark=%3 navy=%4: %5").arg(role.id_, back).arg(dark).arg(value == fm::style::ThemeManager::DarkTone::Navy).arg(ratio)));
                }
            }
        }
        theme.setDarkTone(tone);
        CompareSettingsDialog dialog(CompareSettings::Load(), nullptr); dialog.show();
        dialog.findChild<QTabWidget*>("compareSettingsTabs")->setCurrentIndex(3); dialog.findChild<QComboBox*>("colorMode")->setCurrentIndex(0);
        auto* group = dialog.findChild<QComboBox*>("colorGroup"); group->setCurrentIndex(group->findText(QString::fromUtf8("구문 강조")));
        auto* comment = dialog.findChild<QLineEdit*>("color_syntaxComment"); QVERIFY(comment); QVERIFY(dialog.findChild<QLineEdit*>("color_syntaxInactive"));
        QVERIFY(!dialog.findChild<QLabel*>("colorContrast")->text().contains(QString::fromUtf8("주석")));
        comment->setText("#f4f4f4"); QVERIFY(dialog.findChild<QLabel*>("colorContrast")->text().contains(QString::fromUtf8("주석")));
        dialog.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
        QCOMPARE(CompareSettings::Load().colors_[0]["syntaxComment"].toString(), QString("#f4f4f4"));
        dialog.reject();
    }
    void syntaxManualOverrideAndPersistence()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left.txt"); request.file2_ = dir.filePath("right.txt");
        write(request.file1_, "def value():\n    return 1\n"); write(request.file2_, "def value():\n    return 2\n");
        {
            CompareWindow window(request); window.show();
            QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("FILE 1"), 10000); QTRY_VERIFY_WITH_TIMEOUT(!action(window, "취소")->isEnabled(), 10000);
            auto* left = window.findChild<ScintillaEditBase*>("FILE 1"); left->send(SCI_COLOURISE, 0, -1); QCOMPARE(int(left->send(SCI_GETSTYLEAT, 0)), 0);
            QVERIFY(window.findChild<QAction*>("syntax_auto")->isChecked());
            window.findChild<QAction*>("syntax_python")->trigger();
            left->send(SCI_COLOURISE, 0, -1); QCOMPARE(int(left->send(SCI_GETSTYLEAT, 0)), SCE_P_WORD);
            QVERIFY(window.findChild<QLabel*>("format_FILE 1")->text().contains(QString::fromUtf8("Python (지정)")));
            // Structure analysis follows the chosen language.
            auto* table = window.findChild<QTableView*>("semanticTable"); QTRY_COMPARE_WITH_TIMEOUT(table->model()->rowCount(), 1, 10000);
            window.findChild<QAction*>("syntax_auto")->trigger();
            QVERIFY(window.findChild<QLabel*>("format_FILE 1")->text().contains(QString::fromUtf8("일반 텍스트 (자동)")));
        }
        Request merge; merge.mode_ = "merge"; merge.file1_ = request.file1_; merge.file2_ = request.file2_; merge.base_ = dir.filePath("base.txt");
        merge.output_ = dir.filePath("out.txt"); merge.syntax_ = "python"; write(merge.base_, "def value():\n    return 0\n");
        const auto work = dir.filePath("work.hcmerge");
        {
            CompareWindow first(merge); first.show(); QTRY_VERIFY_WITH_TIMEOUT(first.findChild<ScintillaEditBase*>("RESULT"), 10000);
            QTRY_VERIFY_WITH_TIMEOUT(!action(first, "취소")->isEnabled(), 10000);
            first.SaveWork(work); QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(work), 10000); QTRY_VERIFY_WITH_TIMEOUT(!action(first, "취소")->isEnabled(), 10000);
            QVERIFY(readBytes(work).contains("\"syntax\":\"python\""));
        }
        merge.syntax_ = "auto"; CompareWindow second(merge); second.show();
        QTRY_VERIFY_WITH_TIMEOUT(second.findChild<ScintillaEditBase*>("RESULT"), 10000); QTRY_VERIFY_WITH_TIMEOUT(!action(second, "취소")->isEnabled(), 10000);
        QVERIFY(second.findChild<QAction*>("syntax_auto")->isChecked());
        second.LoadWork(work); QTRY_VERIFY_WITH_TIMEOUT(second.findChild<QAction*>("syntax_python")->isChecked(), 10000);
        auto* result = second.findChild<ScintillaEditBase*>("RESULT"); result->send(SCI_COLOURISE, 0, -1);
        QCOMPARE(int(result->send(SCI_GETSTYLEAT, 0)), SCE_P_WORD);
    }
    void largeSyntaxOverride()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left.txt"); request.file2_ = dir.filePath("right.txt");
        write(request.file1_, "def value():\n    return 1\n"); write(request.file2_, "def value():\n    return 2\n");
        LargeTextView view(request, OpenLargeTextSession(request, {}), nullptr); view.resize(1300, 800); view.show(); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000);
        auto* left = view.findChild<ScintillaEditBase*>("largeTextLeft"); QCOMPARE(int(left->send(SCI_GETSTYLEAT, 0)), 0);
        view.SetSyntax("python"); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000);
        QCOMPARE(int(left->send(SCI_GETSTYLEAT, 0)), SCE_P_WORD); QCOMPARE(view.Language(0).id_, QString("python"));
        const auto work = dir.filePath("syntax.hclarge"); view.SaveWork(work); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000);
        view.SetSyntax("auto"); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QCOMPARE(int(left->send(SCI_GETSTYLEAT, 0)), 0);
        view.LoadWork(work); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy() && view.Syntax() == "python", 10000); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000);
        QCOMPARE(int(left->send(SCI_GETSTYLEAT, 0)), SCE_P_WORD);
    }
    // Edits are analyzed in the resident worker: the edited input sends a range, the
    // other input is answered from cache. Panes show the function at the caret.
    void sourceFunctionsLiveEditing()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left.cpp"); r.file2_ = dir.filePath("right.cpp");
        const QByteArray a = "int alpha() { return 1; }\n", b = "int beta() { return 2; }\n";
        write(r.file1_, a + b); write(r.file2_, a + b);
        CompareWindow window(r); window.resize(1300, 800); window.show(); auto* table = window.findChild<QTableView*>("semanticTable");
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("FILE 2"), 10000); QTRY_VERIFY_WITH_TIMEOUT(!action(window, "취소")->isEnabled(), 10000);
        auto* left = window.findChild<ScintillaEditBase*>("FILE 1"); auto* right = window.findChild<ScintillaEditBase*>("FILE 2");
        QTRY_VERIFY_WITH_TIMEOUT(left->send(SCI_INDICATORVALUEAT, functionNameIndicator, a.indexOf("alpha")) != 0, 10000);
        QCOMPARE(left->send(SCI_INDICATORVALUEAT, functionNameIndicator, 0), sptr_t(0));
        left->setFocus(); left->send(SCI_GOTOPOS, a.size() + 6);
        QTRY_COMPARE(window.findChild<QLabel*>("function_FILE 1")->text(), QString::fromUtf8("함수 beta"));
        const auto before = ResidentSourceWorkerStats();
        right->send(SCI_SETSEL, a.indexOf("1;"), a.indexOf("1;") + 1); right->send(SCI_REPLACESEL, 0, reinterpret_cast<sptr_t>("5"));
        QTRY_COMPARE_WITH_TIMEOUT(table->model()->rowCount(), 1, 10000);
        QCOMPARE(table->model()->data(table->model()->index(0, 1)).toString(), QString::fromUtf8("수정"));
        const auto after = ResidentSourceWorkerStats();
        QVERIFY(after.edits_ > before.edits_); QVERIFY(after.cached_ > before.cached_); QCOMPARE(after.opens_, before.opens_);
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/live-functions.png"));
        right->send(SCI_UNDO); QTRY_COMPARE_WITH_TIMEOUT(table->model()->rowCount(), 0, 10000);
    }
    void initTestCase()
    {
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        QCoreApplication::setOrganizationName("HyperCompareTests"); QCoreApplication::setApplicationName("UI");
        qApp->setProperty("compareSettingsDirectory", settings_.path());
        auto& theme = fm::style::ThemeManager::instance(); theme.setDesign(hc::theme::ProductDesign); theme.install(*qApp);
    }
    void init()
    {
        Preferences{}.Remove("compare/customizationV1");
        SetActiveCompareSettings(CompareSettings::Load());
        Preferences settings; settings.SetValue("view/alignSourceRows", false);
        settings.SetValue("view/alignAllPanes", false);
        settings.SetValue("view/inlineHighlights", true);
        settings.SetValue("view/overview", true); settings.SetValue("view/synchronizeSources", true);
        settings.SetValue("find/caseSensitive", false); settings.SetValue("find/wholeWord", false);
    }
    void jsonPreferencesMigrationAndIsolation()
    {
        QTemporaryDir Directory; QVERIFY(Directory.isValid());
        const auto Previous = qApp->property("compareSettingsDirectory");
        const auto Restore = qScopeGuard([Previous] { qApp->setProperty("compareSettingsDirectory", Previous); });
        qApp->setProperty("compareSettingsDirectory", QVariant{});
        QCOMPARE(Preferences::FileName(), QDir(QCoreApplication::applicationDirPath()).filePath("HyperCompare.json"));
        qApp->setProperty("compareSettingsDirectory", Directory.path());
        QSettings Legacy(Directory.filePath("legacy.ini"), QSettings::IniFormat);
        const auto Customization = QJsonDocument(QJsonObject{{"version", 1}, {"shortcuts", QJsonObject{{"navigate.next", "Ctrl+F8"}}}}).toJson(QJsonDocument::Compact);
        Legacy.setValue("theme/mode", "light"); Legacy.setValue("find/wholeWord", true);
        Legacy.setValue("compare/customizationV1", Customization); Legacy.setValue("future/option", 42); Legacy.sync();
        const auto Original = readBytes(Legacy.fileName());
        Preferences Imported; QVERIFY2(Imported.ImportLegacy(Legacy), qPrintable(Imported.Error()));
        const auto Json = QJsonDocument::fromJson(readBytes(Preferences::FileName())).object();
        QCOMPARE(Json["schemaVersion"].toInt(), 1);
        QCOMPARE(Json["theme"].toObject()["mode"].toString(), QString("light"));
        QVERIFY(Json["find"].toObject()["wholeWord"].toBool());
        QVERIFY(Json["compare"].toObject()["customizationV1"].isObject());
        QCOMPARE(CompareSettings::Load().shortcuts_["navigate.next"].toString(), QString("Ctrl+F8"));
        Preferences Other;
        QVERIFY(Imported.SetValue("theme/mode", "dark")); QVERIFY(Other.SetValue("directory/level", "binary"));
        QCOMPARE(Imported.Value("directory/level").toString(), QString("binary"));
        QCOMPARE(Other.Value("theme/mode").toString(), QString("dark"));
        QCOMPARE(Preferences{}.Value("theme/mode").toString(), QString("dark"));
        QCOMPARE(Preferences{}.Value("directory/level").toString(), QString("binary"));
        QCOMPARE(Preferences{}.Value("future/option").toInt(), 42);
        QVERIFY(Imported.ImportLegacy(Legacy)); // An existing JSON file always wins over the old settings.
        QCOMPARE(Preferences{}.Value("theme/mode").toString(), QString("dark"));
        QCOMPARE(readBytes(Legacy.fileName()), Original);
    }
    void jsonPreferencesFailurePreservesSource()
    {
        QTemporaryDir Directory; QVERIFY(Directory.isValid());
        const auto Previous = qApp->property("compareSettingsDirectory");
        const auto Restore = qScopeGuard([Previous] { qApp->setProperty("compareSettingsDirectory", Previous); });
        qApp->setProperty("compareSettingsDirectory", Directory.path());
        const auto Path = Preferences::FileName();
        { QFile File(Path); QVERIFY(File.open(QIODevice::WriteOnly)); QCOMPARE(File.write("{broken"), 7); }
        auto Settings = CompareSettings::Load(); QVERIFY(!Settings.warnings_.isEmpty());
        Settings.theme_ = "dark"; QString Error; QVERIFY(!Settings.Save(Error)); QVERIFY(Error.contains("invalid-json"));
        QCOMPARE(readBytes(Path), QByteArray("{broken"));
        QVERIFY(QFile::remove(Path)); QVERIFY(Preferences{}.SetValue("theme/mode", "light"));
        const auto Before = readBytes(Path);
        QLockFile Lock(Path + ".lock"); QVERIFY(Lock.tryLock(0));
        Preferences Blocked; QVERIFY(!Blocked.SetValue("theme/mode", "dark")); QVERIFY(Blocked.Error().contains("file-locked"));
        QCOMPARE(readBytes(Path), Before);
    }
    void customizationPersistenceAndValidation()
    {
        auto settings = CompareSettings::Load();
        settings.shortcuts_["navigate.next"] = "Ctrl+F8"; settings.shortcuts_["find.all"] = "";
        settings.shortcuts_["future.command"] = "Alt+F10";
        settings.colors_[0]["modifiedBg"] = "#eeddaa"; settings.colors_[1]["modifiedBg"] = "#554422";
        settings.colors_[1]["barModified"] = "#abcdef"; settings.linked_[1] = false;
        QString error; QVERIFY2(settings.Save(error), qPrintable(error)); auto loaded = CompareSettings::Load();
        QCOMPARE(loaded, settings); QCOMPARE(CompareKeys("find.all", loaded.shortcuts_).size(), 0);
        QCOMPARE(CompareKeys("navigate.next", loaded.shortcuts_).first(), QKeySequence("Ctrl+F8"));
        QCOMPARE(loaded.shortcuts_["future.command"].toString(), QString("Alt+F10"));
        loaded.shortcuts_["navigate.next"] = "F3"; QVERIFY(!loaded.Save(error)); QVERIFY(error.contains(QString::fromUtf8("다음 찾기")));
        QCOMPARE(CompareSettings::Load(), settings);
        for (const auto* key : {"Ctrl+C", "Ctrl+V", "Escape", "Tab", "A", "Alt+F4", "Ctrl+Alt+K"}) QVERIFY(!CompareKeyError(QKeySequence(key)).isEmpty());
        QVERIFY(CompareKeyError(QKeySequence("Ctrl+F8")).isEmpty());
        loaded = settings; loaded.colors_[1]["modifiedBg"] = "bad-value";
        // Corrupt input is repaired on load without discarding unrelated overrides.
        QVERIFY(loaded.Save(error)); loaded = CompareSettings::Load();
        QVERIFY(!loaded.colors_[1].contains("modifiedBg")); QVERIFY(!loaded.warnings_.isEmpty());
        QCOMPARE(loaded.shortcuts_["navigate.next"].toString(), QString("Ctrl+F8"));
        auto malformed = QJsonDocument::fromJson(Preferences{}.Value("compare/customizationV1").toByteArray()).object();
        auto keys = malformed["shortcuts"].toObject(); keys["navigate.next"] = "F3"; keys["file.open"] = "Ctrl+9"; malformed["shortcuts"] = keys;
        Preferences{}.SetValue("compare/customizationV1", QJsonDocument(malformed).toJson(QJsonDocument::Compact));
        loaded = CompareSettings::Load(); QVERIFY(!loaded.shortcuts_.contains("navigate.next"));
        QCOMPARE(loaded.shortcuts_["file.open"].toString(), QString("Ctrl+9")); QCOMPARE(loaded.shortcuts_["future.command"].toString(), QString("Alt+F10"));
    }
    void customizationDialogDraftAndCapture()
    {
        CompareSettingsDialog dialog(CompareSettings::Load(), nullptr); dialog.show();
        auto* tabs = dialog.findChild<QTabWidget*>("compareSettingsTabs"); tabs->setCurrentIndex(2);
        auto* search = dialog.findChild<QLineEdit*>("shortcutSearch"); search->setText(QString::fromUtf8("다음 차이"));
        auto* capture = dialog.findChild<QLineEdit*>("shortcutCapture"); auto* assign = dialog.findChild<QPushButton*>("shortcutAssign");
        QTest::keyClick(capture, Qt::Key_F3); QVERIFY(!assign->isEnabled());
        QVERIFY(dialog.findChild<QLabel*>("shortcutConflict")->text().contains(QString::fromUtf8("다음 찾기")));
        QTest::keyClick(capture, Qt::Key_Escape); QVERIFY(dialog.isVisible()); QVERIFY(capture->text().isEmpty());
        QTest::keyClick(capture, Qt::Key_F8, Qt::ControlModifier); QVERIFY(assign->isEnabled()); assign->click();
        auto* buttons = dialog.findChild<QDialogButtonBox*>(); buttons->button(QDialogButtonBox::Apply)->click();
        QCOMPARE(CompareSettings::Load().shortcuts_["navigate.next"].toString(), QString("Ctrl+F8"));
        tabs->setCurrentIndex(3); dialog.findChild<QComboBox*>("colorMode")->setCurrentIndex(1);
        auto* color = dialog.findChild<QLineEdit*>("color_modifiedBg"); QVERIFY(color); color->setText("#abcdef");
        buttons->button(QDialogButtonBox::Apply)->click(); color->setText("#123456"); dialog.reject();
        QCOMPARE(CompareSettings::Load().colors_[1]["modifiedBg"].toString(), QString("#abcdef"));
        CompareSettingsDialog restored(CompareSettings::Load(), nullptr); restored.show();
        restored.findChild<QTabWidget*>("compareSettingsTabs")->setCurrentIndex(3); restored.findChild<QComboBox*>("colorMode")->setCurrentIndex(1);
        auto* hex = restored.findChild<QLineEdit*>("color_modifiedBg"); hex->setText("#bad");
        auto* controls = restored.findChild<QDialogButtonBox*>(); QVERIFY(!controls->button(QDialogButtonBox::Ok)->isEnabled());
        hex->setText("#102030"); QVERIFY(controls->button(QDialogButtonBox::Ok)->isEnabled());
        restored.findChild<QComboBox*>("colorGroup")->setCurrentIndex(1); auto* linked = restored.findChild<QCheckBox*>("linkOverviewColors");
        linked->setChecked(false); restored.findChild<QLineEdit*>("color_barModified")->setText("#fedcba");
        linked->setChecked(true); linked->setChecked(false); QCOMPARE(restored.findChild<QLineEdit*>("color_barModified")->text(), QString("#FEDCBA"));
        restored.reject();
    }
    void shortcutTableHasNoCellCursor()
    {
        // 행 단위 한 행 선택 표: 선택 채움이 현재 행을 보여 주므로 칸 하나만 두르는 커서 테두리를 그리지 않는다.
        // 같은 칸을 포커스 있음 · 없음으로 그려 픽셀이 같은지 본다(기본 대리자는 스타일 커서를 그려 달라진다).
        CompareSettingsDialog dialog(CompareSettings::Load(), nullptr); dialog.show(); QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        dialog.findChild<QTabWidget*>("compareSettingsTabs")->setCurrentIndex(2);
        auto* keys = dialog.findChild<QTableWidget*>("shortcutTable"); QVERIFY(keys && keys->rowCount() > 0);
        keys->setFocus(); keys->setCurrentCell(0, 1);
        const auto paintCell = [keys](bool Focus) {
            QStyleOptionViewItem option; option.initFrom(keys->viewport()); option.widget = keys;
            option.rect = QRect(QPoint(), keys->visualRect(keys->model()->index(0, 1)).size());
            option.state = QStyle::State_Enabled | QStyle::State_Active | QStyle::State_Selected | (Focus ? QStyle::State_HasFocus : QStyle::State_None);
            option.font = keys->font(); option.fontMetrics = keys->fontMetrics();
            QImage image(option.rect.size(), QImage::Format_ARGB32_Premultiplied); image.fill(Qt::transparent);
            QPainter painter(&image); keys->itemDelegate()->paint(&painter, option, keys->model()->index(0, 1)); painter.end(); return image;
        };
        QCOMPARE(paintCell(true), paintCell(false));
        QStyledItemDelegate plain; QStyleOptionViewItem probe; probe.initFrom(keys->viewport()); probe.widget = keys;
        probe.rect = QRect(QPoint(), keys->visualRect(keys->model()->index(0, 1)).size());
        const auto plainCell = [&](bool Focus) {
            auto option = probe; option.state = QStyle::State_Enabled | QStyle::State_Active | QStyle::State_Selected | (Focus ? QStyle::State_HasFocus : QStyle::State_None);
            QImage image(option.rect.size(), QImage::Format_ARGB32_Premultiplied); image.fill(Qt::transparent);
            QPainter painter(&image); plain.paint(&painter, option, keys->model()->index(0, 1)); painter.end(); return image;
        };
        QVERIFY2(plainCell(true) != plainCell(false), "기본 대리자가 커서를 그리지 않으면 이 검사는 의미가 없다");
        dialog.reject();
    }
    void customizationEditorColorsAndShortcuts()
    {
        auto settings = CompareSettings::Load(); settings.theme_ = "dark";
        settings.shortcuts_["find.open"] = "Ctrl+8"; settings.shortcuts_["edit.undo"] = "Ctrl+7";
        settings.colors_[1]["modifiedBg"] = "#554422"; settings.colors_[1]["removedBg"] = "#663344";
        settings.colors_[1]["addedBg"] = "#224433"; settings.colors_[1]["background"] = "#171923";
        settings.colors_[1]["modifiedFg"] = "#ffeecc";
        QString error; QVERIFY(settings.Save(error));
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left.txt"); request.file2_ = dir.filePath("right.txt");
        write(request.file1_, "same\nold\nend\n"); write(request.file2_, "same\nnew\nend\n");
        CompareWindow window(request); window.show();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("FILE 1"), 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!action(window, "취소")->isEnabled(), 10000);
        auto* editor = window.findChild<ScintillaEditBase*>("FILE 1");
        const auto before = contents(editor); QCOMPARE(editor->send(SCI_STYLEGETBACK, STYLE_DEFAULT), sptr_t(0x231917));
        QCOMPARE(editor->send(SCI_MARKERGET, 1) & (1 << 8), sptr_t(1 << 8));
        QCOMPARE(CompareColor("modifiedBg", true), QColor("#554422"));
        editor->send(SCI_SETINDICATORCURRENT, 19); editor->send(SCI_SETINDICATORVALUE, 7);
        ApplyCompareEditorColors(editor, true);
        QVERIFY(editor->send(SCI_INDICATORVALUEAT, 22, 5) != 0);
        QCOMPARE(editor->send(SCI_GETINDICATORCURRENT), sptr_t(19)); QCOMPARE(editor->send(SCI_GETINDICATORVALUE), sptr_t(7));
        auto* find = window.findChild<FindBar*>("compareFindBar"); QVERIFY(find);
        editor->setFocus(); QTest::keyClick(editor, Qt::Key_8, Qt::ControlModifier); QTRY_VERIFY(find->isVisible());
        find->Close(); editor->setFocus(); QTest::keyClick(editor, Qt::Key_F, Qt::ControlModifier); QVERIFY(!find->isVisible());
        QCOMPARE(contents(editor), before);
        editor->send(SCI_SETSEL, 0, 0); QTest::keyClicks(editor, "x"); const auto edited = contents(editor); QVERIFY(edited != before);
        QTRY_VERIFY_WITH_TIMEOUT(!action(window, "취소")->isEnabled(), 10000);
        QTest::keyClick(editor, Qt::Key_Z, Qt::ControlModifier); QCOMPARE(contents(editor), edited);
        QTest::keyClick(editor, Qt::Key_7, Qt::ControlModifier); QTRY_COMPARE(contents(editor), before);
        window.close();
    }
    void customizationMultipleWindowThemeSettles()
    {
        Request dark; dark.theme_ = "dark"; CompareWindow first(dark);
        QSignalSpy changed(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed);
        Request light; light.theme_ = "light"; CompareWindow second(light);
        QTest::qWait(100);
        QVERIFY(changed.size() < 4);
        QVERIFY(!fm::style::ThemeManager::instance().colors().isDark());
    }
    void customizationNativeScreens()
    {
        const auto path = qEnvironmentVariable("HC_COMPARE_CUSTOM_CAPTURE"); if (path.isEmpty()) return;
        CompareWindow window(Request{}); auto settings = CompareSettings::Load(); settings.theme_ = "dark";
        CompareSettingsDialog dialog(settings, &window); dialog.show(); auto* tabs = dialog.findChild<QTabWidget*>("compareSettingsTabs");
        qInfo("Settings capture DPR: %.2f, logical size: %d x %d", dialog.devicePixelRatioF(), dialog.width(), dialog.height());
        tabs->setCurrentIndex(2); QTest::qWait(100); dialog.grab().save(path + "/shortcuts.png");
        tabs->setCurrentIndex(3); dialog.findChild<QComboBox*>("colorMode")->setCurrentIndex(1); QTest::qWait(100); dialog.grab().save(path + "/colors-dark.png");
        dialog.findChild<QComboBox*>("colorGroup")->setCurrentIndex(1); QTest::qWait(100); dialog.grab().save(path + "/overview.png");
        dialog.findChild<QComboBox*>("colorMode")->setCurrentIndex(0); QTest::qWait(100); dialog.grab().save(path + "/colors-light.png");
        dialog.resize(860, 640); QTest::qWait(100); dialog.grab().save(path + "/narrow.png");
        fm::style::ThemeManager::instance().setScheme(fm::style::ThemeManager::Scheme::Light);
        dialog.resize(1120, 780); QTest::qWait(100); dialog.grab().save(path + "/application-light.png"); dialog.reject();
    }
    void settingsApplyCancelAndIcons()
    {
        Preferences settings; settings.SetValue("theme/dark", false); settings.Remove("theme/mode");
        CompareWindow window(Request{}); window.show();
        CompareWindow other(Request{});
        auto* open = window.findChild<QAction*>("openCompareSettings"); QVERIFY(open); QVERIFY(!open->icon().isNull());
        for (const auto& name : {"comparisonToolbar", "mergeToolbar"})
        {
            auto* toolbar = window.findChild<QToolBar*>(name); QVERIFY(toolbar);
            for (auto* item : toolbar->actions()) if (!item->isSeparator() && !qobject_cast<QWidgetAction*>(item)) QVERIFY2(!item->icon().isNull(), qPrintable(item->text()));
        }
        bool canceled = false;
        QTimer::singleShot(0, &window, [&] {
            auto* dialog = window.findChild<QDialog*>("compareSettingsDialog"); if (!dialog) return;
            auto* theme = dialog->findChild<QComboBox*>("settingsTheme");
            auto* highlight = dialog->findChild<QCheckBox*>("settingsView3");
            const auto capture = qEnvironmentVariable("HC_COMPARE_SETTINGS_CAPTURE");
            if (!capture.isEmpty())
            {
                QTest::qWait(150); dialog->grab().save(capture + "/settings-light.png");
                window.grab().save(capture + "/toolbar-light.png");
                dialog->findChild<QTabWidget*>()->setCurrentIndex(1);
                dialog->grab().save(capture + "/settings-options.png");
            }
            if (theme && highlight) { theme->setCurrentIndex(theme->findData("dark")); highlight->setChecked(false); canceled = true; }
            dialog->reject();
        });
        open->trigger(); QVERIFY(canceled);
        QVERIFY(!settings.Value("theme/dark").toBool()); QVERIFY(settings.Value("view/inlineHighlights").toBool());
        bool applied = false;
        QTimer::singleShot(0, &window, [&] {
            auto* dialog = window.findChild<QDialog*>("compareSettingsDialog"); if (!dialog) return;
            auto* theme = dialog->findChild<QComboBox*>("settingsTheme");
            auto* highlight = dialog->findChild<QCheckBox*>("settingsView3");
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (theme && highlight && buttons)
            {
                theme->setCurrentIndex(theme->findData("dark")); highlight->setChecked(false);
                buttons->button(QDialogButtonBox::Apply)->click();
                applied = settings.Value("theme/dark").toBool() && !settings.Value("view/inlineHighlights").toBool()
                    && other.findChild<QAction*>("darkTheme")->isChecked();
                QTest::qWait(150);
                const auto capture = qEnvironmentVariable("HC_COMPARE_SETTINGS_CAPTURE");
                if (!capture.isEmpty()) { dialog->grab().save(capture + "/settings-dark.png"); window.grab().save(capture + "/toolbar-dark.png"); }
                theme->setCurrentIndex(0); highlight->setChecked(true);
            }
            dialog->reject();
        });
        open->trigger(); QVERIFY(applied); QVERIFY(settings.Value("theme/dark").toBool()); QVERIFY(!settings.Value("view/inlineHighlights").toBool());
        CompareWindow restored(Request{}); QVERIFY(restored.findChild<QAction*>("darkTheme")->isChecked());
        bool accepted = false;
        QTimer::singleShot(0, &window, [&] {
            auto* dialog = window.findChild<QDialog*>("compareSettingsDialog"); if (!dialog) return;
            auto* theme = dialog->findChild<QComboBox*>("settingsTheme"); auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (theme && buttons) { theme->setCurrentIndex(0); accepted = true; buttons->button(QDialogButtonBox::Ok)->click(); }
            else dialog->reject();
        });
        open->trigger(); QVERIFY(accepted); QVERIFY(!settings.Value("theme/dark").toBool());
        QVERIFY(!other.findChild<QAction*>("darkTheme")->isChecked());
    }
    void largeEmptySourceAlignment()
    {
        Preferences{}.SetValue("view/alignSourceRows", true);
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("empty.txt"); request.file2_ = dir.filePath("large.txt");
        QByteArray text; for (int i = 0; i < 20000; ++i) text += "inserted-" + QByteArray::number(i) + '\n';
        write(request.file1_, {}); write(request.file2_, text); QElapsedTimer elapsed; elapsed.start(); CompareWindow window(request); window.show();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("FILE 1"), 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!action(window, "취소")->isEnabled(), 10000);
        auto* left = window.findChild<ScintillaEditBase*>("FILE 1"); auto* right = window.findChild<ScintillaEditBase*>("FILE 2"); QVERIFY(left); QVERIFY(right);
        QCOMPARE(contents(left), QByteArray{}); QCOMPARE(contents(right), text); QCOMPARE(left->send(GetLeadingRows), sptr_t(20000));
        left->send(SCI_SETFIRSTVISIBLELINE, 10000); QTRY_COMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(10000));
        QVERIFY(!left->send(SCI_CANUNDO)); QVERIFY(!right->send(SCI_CANUNDO)); QCOMPARE(contents(left), QByteArray{}); qInfo("20000 inserted lines GUI ready and aligned: %lld ms", elapsed.elapsed()); window.close();
    }
    void docxParagraphViewAndCoverage()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left.docx"); request.file2_ = dir.filePath("right.docx");
        write(request.file1_, test::Docx(test::Paragraph(QString::fromUtf8("공통 제목")) + test::Paragraph(QString::fromUtf8("변경 전 본문"))));
        write(request.file2_, test::Docx(test::Paragraph(QString::fromUtf8("공통 제목")) + test::Paragraph(QString::fromUtf8("변경 후 본문")) + test::Paragraph(QString::fromUtf8("추가 문단"))));
        CompareWindow window(request); window.show(); QTRY_VERIFY_WITH_TIMEOUT(window.findChild<QWidget*>("docxCompareView"), 10000);
        auto* table = window.findChild<QTableView*>("docxParagraphTable"); QCOMPARE(table->model()->rowCount(), 2); QAbstractItemModelTester tester(table->model(), QAbstractItemModelTester::FailureReportingMode::QtTest);
        auto* left = window.findChild<QPlainTextEdit*>("docxLeftText"); auto* right = window.findChild<QPlainTextEdit*>("docxRightText");
        QCOMPARE(left->toPlainText(), QString::fromUtf8("변경 전 본문")); QCOMPARE(right->toPlainText(), QString::fromUtf8("변경 후 본문")); QVERIFY(left->isReadOnly());
        table->setCurrentIndex(table->model()->index(1, 0)); QVERIFY(left->toPlainText().isEmpty()); QCOMPARE(right->toPlainText(), QString::fromUtf8("추가 문단"));
        QVERIFY(window.findChild<QLabel*>("docxCoverage")->text().contains(QString::fromUtf8("제외"))); QVERIFY(!action(window, "결과 저장")->isEnabled());
        auto* tabs = window.findChild<QTabWidget*>("docxTabs"); tabs->setCurrentIndex(1); QCOMPARE(window.findChild<QTableView*>("archiveTable")->model()->rowCount(), 4); tabs->setCurrentIndex(0);
        table->setCurrentIndex(table->model()->index(0, 0));
        action(window, "Dark")->setChecked(false); QTest::qWait(50); QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/docx-light.png"));
        action(window, "Dark")->setChecked(true); QTest::qWait(50); QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/docx-dark.png")); window.close();
    }
    void zipViewContentsFiltersAndThemes()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left.zip"); request.file2_ = dir.filePath("right.zip");
        write(request.file1_, test::StoredZip({{"same.txt", "same"}, {"src/main.cpp", "left"}, {"left-only.txt", "left"}}));
        write(request.file2_, test::StoredZip({{"same.txt", "same"}, {"src/main.cpp", "right"}, {"right-only.txt", "right"}}));
        CompareWindow window(request); window.show(); QTRY_VERIFY_WITH_TIMEOUT(window.findChild<QWidget*>("archiveCompareView"), 10000);
        auto* table = window.findChild<QTableView*>("archiveTable"); QCOMPARE(table->model()->rowCount(), 4); QAbstractItemModelTester tester(table->model(), QAbstractItemModelTester::FailureReportingMode::QtTest);
        auto* status = window.findChild<QComboBox*>("archiveStatus"); status->setCurrentIndex(1); QCOMPARE(table->model()->rowCount(), 3);
        auto* query = window.findChild<QLineEdit*>("archiveQuery"); query->setText("main"); QCOMPARE(table->model()->rowCount(), 1); QCOMPARE(table->model()->data(table->model()->index(0, 1)).toString(), QString::fromUtf8("내용 다름")); query->clear();
        auto* save = action(window, "활성 압축 저장"); QVERIFY(save); QVERIFY(save->isEnabled()); QVERIFY(window.findChildren<ScintillaEditBase*>().isEmpty());
        action(window, "Dark")->setChecked(false); QTest::qWait(50); QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/zip-light.png"));
        action(window, "Dark")->setChecked(true); QTest::qWait(50); QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/zip-dark.png"));
        window.close();
    }
    void pngViewOriginalRasterZoomAndThemes()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left.png"); request.file2_ = dir.filePath("right.png");
        QImage left(640, 480, QImage::Format_RGBA8888); left.fill(QColor(240, 245, 250));
        { QPainter painter(&left); painter.fillRect(50, 50, 240, 180, QColor("#437ead")); painter.fillRect(350, 210, 160, 180, QColor(100, 160, 110, 160)); }
        auto right = left.copy(); { QPainter painter(&right); painter.fillRect(80, 80, 160, 100, QColor("#bd765d")); }
        QVERIFY(left.save(request.file1_, "PNG")); QVERIFY(right.save(request.file2_, "PNG"));
        CompareWindow window(request); window.show(); QTRY_VERIFY_WITH_TIMEOUT(window.findChild<QWidget*>("imageCompareView"), 10000);
        auto* view = static_cast<ImageCompareView*>(window.findChild<QWidget*>("imageCompareView"));
        QCOMPARE(view->Image(0).size(), left.size()); QCOMPARE(view->Image(1).pixelColor(100, 100), right.pixelColor(100, 100));
        QVERIFY(window.findChildren<ScintillaEditBase*>().isEmpty()); QVERIFY(!action(window, "결과 저장")->isEnabled());
        auto* zoom = view->findChild<QComboBox*>("imageZoom"); zoom->setCurrentIndex(4);
        auto* area = view->findChild<QScrollArea*>("imageArea0"); QCOMPARE(area->widget()->size(), QSize(1280, 960)); QVERIFY(!area->widgetResizable());
        zoom->setCurrentIndex(0); QVERIFY(area->widgetResizable());
        auto* Mode = view->findChild<QComboBox*>("imageMode"); QVERIFY(Mode && Mode->isEnabled());
        const auto Summary = view->findChild<QLabel*>("imageCompareStatus")->text();
        QVERIFY(Summary.contains("16000"));
        for (int At : {1, 2, 3, 0}) {
            Mode->setCurrentIndex(At);
            view->findChild<QSpinBox*>("imageTolerance")->setValue(255);
            QCOMPARE(view->findChild<QLabel*>("imageCompareStatus")->text(), Summary);
            QCOMPARE(view->Image(0).pixelColor(100, 100), left.pixelColor(100, 100));
        }
        action(window, "Dark")->setChecked(false); QTest::qWait(50); QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/png-light.png"));
        action(window, "Dark")->setChecked(true); QTest::qWait(50); QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/png-dark.png"));
        const auto before = view->Image(0).copy(); action(window, "다시 비교")->trigger(); QTRY_VERIFY_WITH_TIMEOUT(!action(window, "취소")->isEnabled(), 10000);
        auto* refreshed = static_cast<ImageCompareView*>(window.findChild<QWidget*>("imageCompareView")); QVERIFY(refreshed); QCOMPARE(refreshed->Image(0), before); window.close();
    }
    void sourceFunctionsNavigationAndPairs()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left.cpp"); request.file2_ = dir.filePath("right.cpp"); request.file3_ = dir.filePath("third.cpp");
        const QByteArray a = "int alpha() { return 1; }\n", b = "int beta() { return 2; }\n", c = "int gamma() { return 3; }\n";
        write(request.file1_, a + b + c); write(request.file2_, b + c + "int alpha() { return 10; }\n"); write(request.file3_, c + a + b);
        CompareWindow window(request); window.show(); auto* table = window.findChild<QTableView*>("semanticTable");
        auto* pairs = window.findChild<QComboBox*>("semanticPairs"); auto* tabs = window.findChild<QTabWidget*>("comparisonDetails");
        QTRY_COMPARE_WITH_TIMEOUT(pairs->count(), 3, 10000); QTRY_VERIFY(!action(window, "취소")->isEnabled());
        tabs->setCurrentIndex(1); QCOMPARE(table->model()->rowCount(), 1);
        QCOMPARE(table->model()->data(table->model()->index(0, 0)).toString(), "alpha");
        QCOMPARE(table->model()->data(table->model()->index(0, 1)).toString(), QString::fromUtf8("이동 + 수정"));
        table->setCurrentIndex(table->model()->index(0, 0)); window.findChild<QPushButton*>("semanticReveal")->click();
        auto* first = window.findChild<ScintillaEditBase*>("FILE 1"); auto* second = window.findChild<ScintillaEditBase*>("FILE 2");
        QVERIFY(first); QVERIFY(second); QCOMPARE(first->send(SCI_GETSELECTIONSTART), sptr_t(0)); QCOMPARE(second->send(SCI_GETSELECTIONSTART), sptr_t(b.size() + c.size()));
        QCOMPARE(contents(first), a + b + c); QVERIFY(!first->send(SCI_CANUNDO));
        action(window, "Dark")->setChecked(false); QTest::qWait(40); QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/functions-light.png"));
        action(window, "Dark")->setChecked(true); QTest::qWait(40); QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/functions-dark.png"));
        pairs->setCurrentIndex(2); QCOMPARE(window.findChild<QComboBox*>("comparePairSelector")->currentIndex(), 2);
        QAbstractItemModelTester tester(table->model(), QAbstractItemModelTester::FailureReportingMode::QtTest);
        window.close();
    }
    void sourceFunctionRenameNavigation()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left.cpp"); request.file2_ = dir.filePath("right.cpp");
        const QByteArray body = "(int x){if(x < 0) return -x; return x * 2 + 1;}";
        write(request.file1_, "int oldName" + body); write(request.file2_, "// prefix\nint newName" + body);
        CompareWindow window(request); window.show(); auto* table = window.findChild<QTableView*>("semanticTable");
        QTRY_COMPARE_WITH_TIMEOUT(table->model()->rowCount(), 1, 10000); QTRY_VERIFY(!action(window, "취소")->isEnabled());
        window.findChild<QTabWidget*>("comparisonDetails")->setCurrentIndex(1);
        QCOMPARE(table->model()->data(table->model()->index(0, 0)).toString(), QString::fromUtf8("oldName → newName"));
        QCOMPARE(table->model()->data(table->model()->index(0, 1)).toString(), QString::fromUtf8("이름 변경 추정"));
        QVERIFY(window.findChild<QLabel*>("semanticCoverage")->text().contains(QString::fromUtf8("이름 변경 추정 1")));
        table->setCurrentIndex(table->model()->index(0, 0)); window.findChild<QPushButton*>("semanticReveal")->click();
        auto* second = window.findChild<ScintillaEditBase*>("FILE 2"); QVERIFY(second);
        QCOMPARE(second->send(SCI_GETSELECTIONSTART), sptr_t(10)); QVERIFY(!second->send(SCI_CANUNDO));
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/function-rename.png")); window.close();
    }
    void sourceFunctionRenameModifiedAnnotation()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left.cpp"); r.file2_ = dir.filePath("right.cpp");
        const QByteArray body = "(int x){ int y = x * 2; y += x; y -= x; if (y < x) { y += x; } return y + x; }";
        auto changed = body; changed.replace("* 2", "* 3"); write(r.file1_, "int oldName" + body); write(r.file2_, "int newName" + changed);
        CompareWindow window(r); window.resize(1300, 800); window.show(); auto* table = window.findChild<QTableView*>("semanticTable");
        QTRY_COMPARE_WITH_TIMEOUT(table->model()->rowCount(), 1, 10000); QTRY_VERIFY(!action(window, "취소")->isEnabled());
        window.findChild<QTabWidget*>("comparisonDetails")->setCurrentIndex(1);
        QCOMPARE(table->model()->data(table->model()->index(0, 1)).toString(), QString::fromUtf8("이름 변경 추정 + 본문 수정"));
        QVERIFY(table->model()->data(table->model()->index(0, 1), Qt::ToolTipRole).toString().contains("숫자 리터럴"));
        table->setCurrentIndex(table->model()->index(0, 0)); window.findChild<QPushButton*>("semanticReveal")->click();
        auto* right = window.findChild<ScintillaEditBase*>("FILE 2"); QCOMPARE(contents(right), "int newName" + changed); QVERIFY(!right->send(SCI_CANUNDO));
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/function-rename-modified.png")); window.close();
    }
    void sourcePythonFunctionNavigation()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left.py"); r.file2_ = dir.filePath("right.py");
        write(r.file1_, "class Box:\n    @staticmethod\n    def value():\n        return 1\n");
        const QByteArray changed = "class Box:\n    @staticmethod\n    def value():\n        return 2\n"; write(r.file2_, changed);
        CompareWindow window(r); window.resize(1300, 800); window.show(); auto* table = window.findChild<QTableView*>("semanticTable");
        QTRY_COMPARE_WITH_TIMEOUT(table->model()->rowCount(), 1, 10000); QTRY_VERIFY(!action(window, "취소")->isEnabled());
        window.findChild<QTabWidget*>("comparisonDetails")->setCurrentIndex(1);
        QCOMPARE(table->model()->data(table->model()->index(0, 0)).toString(), QString("Box::value"));
        QVERIFY(window.findChild<QLabel*>("semanticCoverage")->toolTip().contains(QString::fromUtf8("중첩 함수")));
        QCOMPARE(table->model()->data(table->model()->index(0, 1)).toString(), QString::fromUtf8("수정"));
        table->setCurrentIndex(table->model()->index(0, 0)); window.findChild<QPushButton*>("semanticReveal")->click();
        auto* right = window.findChild<ScintillaEditBase*>("FILE 2"); QCOMPARE(contents(right), changed); QVERIFY(!right->send(SCI_CANUNDO));
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/python-function.png")); window.close();
    }
    void sourcePythonTokenRenameAnnotation()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left.py"); r.file2_ = dir.filePath("right.py");
        const QByteArray body = "(x):\n    y = x * 2\n    y += x\n    y -= x\n    y *= x\n    y /= x\n    y += y\n    if y > x:\n        y += x\n    return y + x\n";
        auto changed = body; changed.replace("* 2", "/ 2"); write(r.file1_, "def oldName" + body); write(r.file2_, "def newName" + changed);
        CompareWindow window(r); window.resize(1300, 800); window.show(); auto* table = window.findChild<QTableView*>("semanticTable");
        QTRY_COMPARE_WITH_TIMEOUT(table->model()->rowCount(), 1, 10000); QTRY_VERIFY(!action(window, "취소")->isEnabled());
        window.findChild<QTabWidget*>("comparisonDetails")->setCurrentIndex(1);
        QCOMPARE(table->model()->data(table->model()->index(0, 1)).toString(), QString::fromUtf8("이름 변경 추정 + 본문 수정"));
        table->setCurrentIndex(table->model()->index(0, 0)); window.findChild<QPushButton*>("semanticReveal")->click();
        auto* right = window.findChild<ScintillaEditBase*>("FILE 2"); QCOMPARE(contents(right), "def newName" + changed); QVERIFY(!right->send(SCI_CANUNDO));
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/python-token-rename.png")); window.close();
    }
    void sourcePythonNumericRenameAnnotation()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left.py"); r.file2_ = dir.filePath("right.py");
        const QByteArray body = "(x):\n    y = x * 2\n    y += x\n    y -= x\n    y *= x\n    if y > x:\n        y += x\n    return y + x\n";
        auto changed = body; changed.replace("* 2", "* 3"); write(r.file1_, "def oldName" + body); write(r.file2_, "def newName" + changed);
        CompareWindow window(r); window.resize(1300, 800); window.show(); auto* table = window.findChild<QTableView*>("semanticTable");
        QTRY_COMPARE_WITH_TIMEOUT(table->model()->rowCount(), 1, 10000); QTRY_VERIFY(!action(window, "취소")->isEnabled());
        window.findChild<QTabWidget*>("comparisonDetails")->setCurrentIndex(1);
        QCOMPARE(table->model()->data(table->model()->index(0, 1)).toString(), QString::fromUtf8("이름 변경 추정 + 본문 수정"));
        table->setCurrentIndex(table->model()->index(0, 0)); window.findChild<QPushButton*>("semanticReveal")->click();
        auto* right = window.findChild<ScintillaEditBase*>("FILE 2"); QCOMPARE(contents(right), "def newName" + changed); QVERIFY(!right->send(SCI_CANUNDO));
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/python-numeric-rename.png")); window.close();
    }
    void sourcePythonRenameAnnotation()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left.py"); r.file2_ = dir.filePath("right.py");
        const QByteArray body = "(x):\n    y = x * 2\n    if y > x:\n        y += x\n    return y + x\n";
        auto changed = body; write(r.file1_, "def oldName" + body); write(r.file2_, "def newName" + changed);
        CompareWindow window(r); window.resize(1300, 800); window.show(); auto* table = window.findChild<QTableView*>("semanticTable");
        QTRY_COMPARE_WITH_TIMEOUT(table->model()->rowCount(), 1, 10000); QTRY_VERIFY(!action(window, "취소")->isEnabled());
        window.findChild<QTabWidget*>("comparisonDetails")->setCurrentIndex(1);
        QCOMPARE(table->model()->data(table->model()->index(0, 1)).toString(), QString::fromUtf8("이름 변경 추정"));
        table->setCurrentIndex(table->model()->index(0, 0)); window.findChild<QPushButton*>("semanticReveal")->click();
        auto* right = window.findChild<ScintillaEditBase*>("FILE 2"); QCOMPARE(contents(right), "def newName" + changed); QVERIFY(!right->send(SCI_CANUNDO));
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/python-rename.png")); window.close();
    }
    void sourceFunctionRenameTokenEditAnnotation()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left.cpp"); r.file2_ = dir.filePath("right.cpp");
        const QByteArray body = "(int x){ int y = x * 2; y += x; y -= x; if (y < x) { y += x; } return y + x; }";
        auto changed = body; changed.replace("* 2", "/ 2"); write(r.file1_, "int oldName" + body); write(r.file2_, "int newName" + changed);
        CompareWindow window(r); window.resize(1300, 800); window.show(); auto* table = window.findChild<QTableView*>("semanticTable");
        QTRY_COMPARE_WITH_TIMEOUT(table->model()->rowCount(), 1, 10000); QTRY_VERIFY(!action(window, "취소")->isEnabled());
        window.findChild<QTabWidget*>("comparisonDetails")->setCurrentIndex(1);
        QCOMPARE(table->model()->data(table->model()->index(0, 1)).toString(), QString::fromUtf8("이름 변경 추정 + 본문 수정"));
        QVERIFY(table->model()->data(table->model()->index(0, 1), Qt::ToolTipRole).toString().contains("90%"));
        table->setCurrentIndex(table->model()->index(0, 0)); window.findChild<QPushButton*>("semanticReveal")->click();
        auto* right = window.findChild<ScintillaEditBase*>("FILE 2"); QCOMPARE(contents(right), "int newName" + changed); QVERIFY(!right->send(SCI_CANUNDO));
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/function-rename-token-edit.png")); window.close();
    }
    void sourceFunctionsBaseAndPartialCoverage()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left.cpp"); request.file2_ = dir.filePath("right.cpp"); request.base_ = dir.filePath("base.cpp");
        write(request.file1_, "int first(){return 1;}\nint second(){return 2;}\n");
        write(request.file2_, "int first(){return 2;}\nint second(){return 2;}\n");
        write(request.base_, "int second(){return 2;}\nint first(){return 0;}\nint invalid( {");
        CompareWindow window(request); window.show(); auto* pairs = window.findChild<QComboBox*>("semanticPairs");
        QTRY_COMPARE_WITH_TIMEOUT(pairs->count(), 3, 10000); QTRY_VERIFY(!action(window, "취소")->isEnabled());
        window.findChild<QTabWidget*>("comparisonDetails")->setCurrentIndex(1); pairs->setCurrentIndex(1);
        QCOMPARE(pairs->currentText(), QString::fromUtf8("LEFT ↔ BASE"));
        QVERIFY(window.findChild<QLabel*>("semanticCoverage")->text().contains(QString::fromUtf8("문법 오류")));
        auto* table = window.findChild<QTableView*>("semanticTable"); QVERIFY(table->model()->rowCount() > 0);
        table->setCurrentIndex(table->model()->index(0, 0)); window.findChild<QPushButton*>("semanticReveal")->click();
        auto* base = window.findChild<ScintillaEditBase*>("BASE"); QVERIFY(base); QVERIFY(base->send(SCI_GETSELECTIONEND) > base->send(SCI_GETSELECTIONSTART));
        QVERIFY(!base->send(SCI_CANUNDO)); window.close();
    }
    void directoryGuiCopyOptionsInvalidateAndApply()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right");
        QVERIFY(QDir().mkpath(r.file1_)); QVERIFY(QDir().mkpath(r.file2_)); write(r.file1_ + "/a", "same"); write(r.file1_ + "/a:info", "ADS"); write(r.file2_ + "/a", "same");
        auto compared = Execute(r, std::make_shared<std::atomic_bool>(false), false); DirectoryMergeDialog dialog(r, compared); dialog.show();
        dialog.PrepareTransfer(0, "a"); QTRY_VERIFY_WITH_TIMEOUT(!dialog.Busy(), 10000); QCOMPARE(dialog.Model()->Plan()["schemaVersion"].toInt(), 5);
        for (const auto& name : {"directoryCopyMetadata", "directoryCopyAcl", "directoryCopyStreams"}) { auto* check = dialog.findChild<QCheckBox*>(name); QVERIFY(check); check->setChecked(true); }
        dialog.SavePlan(dir.filePath("stale.json")); QVERIFY(!QFileInfo::exists(dir.filePath("stale.json")));
        dialog.PrepareTransfer(0, "a"); QTRY_VERIFY_WITH_TIMEOUT(!dialog.Busy(), 10000); QVERIFY2(dialog.LastResult().error_.isEmpty(), qPrintable(dialog.LastResult().error_));
        QCOMPARE(dialog.Model()->Plan()["schemaVersion"].toInt(), 5); QVERIFY(dialog.Model()->Plan()["copyPolicy"].toObject()["streams"].toBool());
        dialog.SavePlan(dir.filePath("copy.json")); QTRY_VERIFY_WITH_TIMEOUT(!dialog.Busy(), 10000); dialog.ApplyPlan(false); QTRY_VERIFY_WITH_TIMEOUT(!dialog.Busy(), 10000);
        QVERIFY2(dialog.LastResult().error_.isEmpty(), qPrintable(dialog.LastResult().error_)); QFile stream(r.file2_ + "/a:info"); QVERIFY(stream.open(QIODevice::ReadOnly)); QCOMPARE(stream.readAll(), QByteArray("ADS")); stream.close();
        QVERIFY(dialog.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/directory-copy-options.png")); dialog.close();
    }
    void directoryRenameMenuAndKeyboard()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right");
        QVERIFY(QDir().mkpath(r.file1_)); QVERIFY(QDir().mkpath(r.file2_)); write(r.file1_ + "/a.txt", "left"); write(r.file2_ + "/a.txt", "right");
        auto cancel = std::make_shared<std::atomic_bool>(false); DirectoryView view; view.resize(1400, 600);
        view.SetComparison(r, Execute(r, cancel, false)); view.show(); view.activateWindow(); view.NavigateDifference(1);
        int refreshes = 0; view.levelChanged_ = [&](const QString&) { ++refreshes; };
        QVERIFY(view.findChild<QAction*>("directoryRenameLeft")->isEnabled());
        view.RenameCurrent(0, "../invalid"); QVERIFY(view.Busy()); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000); QVERIFY(!view.LastMutation().error_.isEmpty()); QCOMPARE(refreshes, 0);
        bool prompted = false;
        QTimer::singleShot(0, &view, [&] { if (auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) { prompted = true; dialog->setTextValue("left-renamed.txt"); dialog->accept(); } });
        view.findChild<QAction*>("directoryRenameLeft")->trigger(); QVERIFY(prompted); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000);
        QVERIFY2(view.LastMutation().error_.isEmpty(), qPrintable(view.LastMutation().error_)); QCOMPARE(refreshes, 1); QVERIFY(QFileInfo::exists(r.file1_ + "/left-renamed.txt"));
        view.SetComparison(r, Execute(r, cancel, false)); view.NavigateDifference(1);
        auto* right = view.findChild<QTreeView*>("directoryRightTree"); right->setFocus(); QTest::qWait(30); prompted = false;
        QTimer::singleShot(0, &view, [&] { if (auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) { prompted = true; dialog->setTextValue("right-renamed.txt"); dialog->accept(); } });
        QTest::keyClick(right, Qt::Key_F2); QVERIFY(prompted); QTRY_VERIFY_WITH_TIMEOUT(!view.Busy(), 10000);
        QVERIFY2(view.LastMutation().error_.isEmpty(), qPrintable(view.LastMutation().error_)); QCOMPARE(refreshes, 2); QVERIFY(QFileInfo::exists(r.file2_ + "/right-renamed.txt"));
        view.SetComparison(r, Execute(r, cancel, false)); QVERIFY(view.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/directory-rename.png")); view.close();
    }
    void directoryMultiSelectionRenameAndDelete()
    {
        QTemporaryDir Dir;
        Request Input; Input.file1_ = Dir.filePath("left"); Input.file2_ = Dir.filePath("right");
        QVERIFY(QDir().mkpath(Input.file1_ + "/folder"));
        QVERIFY(QDir().mkpath(Input.file2_));
        write(Input.file1_ + "/a.txt", "left a");
        write(Input.file1_ + "/b.txt", "left b");
        write(Input.file1_ + "/folder/child.txt", "child");
        write(Input.file2_ + "/a.txt", "right a");
        const auto Cancel = std::make_shared<std::atomic_bool>(false);
        DirectoryView View; View.resize(1350, 640); View.SetComparison(Input, Execute(Input, Cancel, false)); View.show(); View.activateWindow();
        auto* Left = View.findChild<QTreeView*>("directoryLeftTree");
        auto* Right = View.findChild<QTreeView*>("directoryRightTree");
        auto* Model = static_cast<DirectoryTreeModel*>(View.findChild<QAbstractItemModel*>("directoryTreeModel"));
        auto* Proxy = qobject_cast<QSortFilterProxyModel*>(Left->model());
        const auto Index = [&](const QString& Path) { return Proxy->mapFromSource(Model->ForPath(Path)); };
        QVERIFY(Index("b.txt").isValid());
        QVERIFY(!Index("b.txt").data(Qt::ForegroundRole).isValid());
        const auto MissingBrush = Index("b.txt").siblingAtColumn(3).data(Qt::ForegroundRole).value<QBrush>();
        QCOMPARE(MissingBrush.color(), fm::style::ThemeManager::instance().colors()[fm::style::Token::Danger]);
        QCOMPARE(Index("b.txt").siblingAtColumn(4).data().toString(), QString("없음"));
        QTest::mouseClick(Left->viewport(), Qt::LeftButton, {}, Left->visualRect(Index("a.txt")).center());
        QTest::mouseClick(Left->viewport(), Qt::LeftButton, Qt::ShiftModifier, Left->visualRect(Index("b.txt")).center());
        QCOMPARE(Left->selectionModel()->selectedRows().size(), 2);
        QCOMPARE(Right->selectionModel()->selectedRows().size(), 2);
        QTRY_VERIFY(Left->hasFocus() && View.isActiveWindow());
        const auto SizeCell = Left->visualRect(Index("b.txt").siblingAtColumn(2));
        const auto Grab = Left->viewport()->grab();
        const auto Image = Grab.toImage();
        const auto Scale = Grab.devicePixelRatio();
        const auto Focus = fm::style::themeColorsFor(Left)[fm::style::Token::Focus];
        const auto Distance = [&Focus](const QColor& Color) {
            return std::abs(Color.red() - Focus.red()) + std::abs(Color.green() - Focus.green()) + std::abs(Color.blue() - Focus.blue());
        };
        const auto X = qRound(SizeCell.center().x() * Scale);
        const auto Inside = Distance(Image.pixelColor(X, qRound((SizeCell.top() + 5) * Scale)));
        bool Line = false;
        for (int Y = qFloor(SizeCell.top() * Scale); Y <= qCeil((SizeCell.top() + 3) * Scale); ++Y)
            Line |= Distance(Image.pixelColor(X, Y)) + 15 < Inside;
        QVERIFY2(Line, "Focus frame must extend across the Size column");
        int Refreshes = 0;
        View.levelChanged_ = [&](const QString&) { ++Refreshes; };
        QTimer::singleShot(0, &View, [&] {
            auto* Dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!Dialog || Dialog->objectName() != "directoryBatchRename") return;
            auto* Names = Dialog->findChild<QTableWidget*>("directoryBatchRenameNames");
            for (int Row = 0; Row < Names->rowCount(); ++Row) Names->item(Row, 1)->setText("renamed-" + Names->item(Row, 1)->text());
            Dialog->accept();
        });
        View.findChild<QAction*>("directoryRenameLeft")->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(!View.Busy(), 10000);
        QVERIFY2(View.LastMutation().error_.isEmpty(), qPrintable(View.LastMutation().error_));
        QCOMPARE(Refreshes, 1);
        QVERIFY(QFileInfo::exists(Input.file1_ + "/renamed-a.txt"));
        QVERIFY(QFileInfo::exists(Input.file1_ + "/renamed-b.txt"));
        QVERIFY(QFileInfo::exists(Input.file2_ + "/a.txt"));
        View.SetComparison(Input, Execute(Input, Cancel, false));
        Left->setCurrentIndex(Index("folder"));
        for (const auto& Path : {QString("folder/child.txt"), QString("renamed-b.txt"), QString("a.txt")})
            Left->selectionModel()->select(Index(Path), QItemSelectionModel::Select | QItemSelectionModel::Rows);
        auto* Delete = View.findChild<QAction*>("directoryDeleteLeft");
        QVERIFY(Delete && Delete->isEnabled());
        const auto ConfirmDelete = [&](bool Permanent, auto Trigger) {
            bool Clicked = false;
            QTimer Timer;
            int Attempts = 0;
            connect(&Timer, &QTimer::timeout, &View, [&] {
                auto* Box = View.findChild<QMessageBox*>("directoryDeleteConfirmation");
                if (Box && Box->isVisible()) {
                    auto* Button = Permanent ? Box->findChild<QPushButton*>("directoryConfirmPermanentDelete") : Box->button(QMessageBox::Cancel);
                    if (Button && Button->isEnabled()) { Timer.stop(); Clicked = true; Button->click(); return; }
                }
                if (++Attempts > 100) {
                    Timer.stop();
                    if (auto* Dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) Dialog->reject();
                }
            });
            Timer.start(20);
            Trigger();
            return Clicked;
        };
        QVERIFY(ConfirmDelete(false, [&] { Delete->trigger(); }));
        QVERIFY(!View.Busy());
        QVERIFY(QFileInfo::exists(Input.file1_ + "/folder/child.txt"));
        Left->setFocus();
        QVERIFY(ConfirmDelete(true, [&] { QTest::keyClick(Left, Qt::Key_Delete); }));
        QTRY_VERIFY_WITH_TIMEOUT(!View.Busy(), 10000);
        QVERIFY2(View.LastMutation().error_.isEmpty(), qPrintable(View.LastMutation().error_));
        QCOMPARE(Refreshes, 2);
        QVERIFY(!QFileInfo::exists(Input.file1_ + "/folder"));
        QVERIFY(!QFileInfo::exists(Input.file1_ + "/renamed-b.txt"));
        QVERIFY(QFileInfo::exists(Input.file1_ + "/renamed-a.txt"));
        QVERIFY(QFileInfo::exists(Input.file2_ + "/a.txt"));
    }
    void directoryGuiTransferSelection()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right");
        QVERIFY(QDir().mkpath(r.file1_)); QVERIFY(QDir().mkpath(r.file2_)); write(r.file1_ + "/a", "left"); write(r.file1_ + "/b", "second"); write(r.file1_ + "/unselected", "skip"); write(r.file2_ + "/keep", "preserved");
        const auto compared = Execute(r, std::make_shared<std::atomic_bool>(false), false);
        DirectoryView view; view.resize(1300, 600); view.SetComparison(r, compared); view.show(); view.NavigateDifference(1);
        auto* Tree = view.findChild<QTreeView*>("directoryLeftTree");
        const auto* Source = static_cast<DirectoryTreeModel*>(view.findChild<QAbstractItemModel*>("directoryTreeModel"));
        const auto* Filter = qobject_cast<QSortFilterProxyModel*>(Tree->model());
        Tree->selectionModel()->select(Filter->mapFromSource(Source->ForPath("b")), QItemSelectionModel::Select | QItemSelectionModel::Rows);
        auto* copy = view.findChild<QPushButton*>("directoryCopyRight"); QVERIFY(copy); QVERIFY(copy->isEnabled()); QTest::mouseClick(copy, Qt::LeftButton);
        auto* dialog = static_cast<DirectoryMergeDialog*>(view.findChild<QDialog*>("directoryMergeDialog")); QVERIFY(dialog); QTRY_VERIFY_WITH_TIMEOUT(!dialog->Busy(), 10000);
        QVERIFY2(dialog->LastResult().error_.isEmpty(), qPrintable(dialog->LastResult().error_)); QCOMPARE(dialog->Model()->Plan()["transfer"].toBool(), true);
        QVERIFY(!dialog->findChild<QLineEdit*>("directoryOutput")->isEnabled()); QCOMPARE(dialog->Model()->Output(), r.file2_);
        for (int row = 0; row < dialog->Model()->rowCount(); ++row) QVERIFY(!dialog->Model()->setData(dialog->Model()->index(row, 1), "omit"));
        dialog->SavePlan(dir.filePath("transfer.json")); QTRY_VERIFY_WITH_TIMEOUT(!dialog->Busy(), 10000);
        dialog->ApplyPlan(false); QTRY_VERIFY_WITH_TIMEOUT(!dialog->Busy(), 10000); QVERIFY2(dialog->LastResult().error_.isEmpty(), qPrintable(dialog->LastResult().error_));
        QFile file(r.file2_ + "/a"); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), QByteArray("left")); file.close();
        QCOMPARE(readBytes(r.file2_ + "/b"), QByteArray("second"));
        QVERIFY(!QFileInfo::exists(r.file2_ + "/unselected"));
        QVERIFY(QFileInfo::exists(r.file2_ + "/keep")); QVERIFY(dialog->grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/directory-transfer.png")); dialog->close(); view.close();
    }
    void directoryGuiPlanChoicesSaveApply()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right");
        QVERIFY(QDir().mkpath(r.file1_)); QVERIFY(QDir().mkpath(r.file2_)); write(r.file1_ + "/a", "left"); write(r.file2_ + "/a", "right");
        const auto cancel = std::make_shared<std::atomic_bool>(false); const auto compared = Execute(r, cancel, false);
        DirectoryMergeDialog dialog(r, compared); dialog.show(); QAbstractItemModelTester tester(dialog.Model(), QAbstractItemModelTester::FailureReportingMode::QtTest);
        dialog.Prepare(dir.filePath("out")); QTRY_VERIFY_WITH_TIMEOUT(!dialog.Busy(), 10000);
        QVERIFY2(dialog.LastResult().error_.isEmpty(), qPrintable(dialog.LastResult().error_)); QCOMPARE(dialog.Model()->Unresolved(), 1);
        const auto choice = dialog.Model()->index(0, 1); QVERIFY(!dialog.Model()->setData(choice, "base"));
        auto* table = dialog.findChild<QTableView*>("directoryPlanTable"); table->setCurrentIndex(choice); table->edit(choice);
        QTRY_VERIFY(table->findChild<QComboBox*>()); auto* editor = table->findChild<QComboBox*>();
        editor->setCurrentIndex(editor->findData("right")); QTest::keyClick(editor, Qt::Key_Return); QTRY_COMPARE(dialog.Model()->Unresolved(), 0);
        fm::style::ThemeManager::instance().setScheme(fm::style::ThemeManager::Scheme::Light);
        QTest::qWait(40); QVERIFY(dialog.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/directory-plan-light.png"));
        fm::style::ThemeManager::instance().setScheme(fm::style::ThemeManager::Scheme::Dark);
        QTest::qWait(40); QVERIFY(dialog.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/directory-plan-dark.png"));
        const auto plan = dir.filePath("plan.json"); dialog.SavePlan(plan); QTRY_VERIFY_WITH_TIMEOUT(!dialog.Busy(), 10000);
        QVERIFY2(dialog.LastResult().error_.isEmpty(), qPrintable(dialog.LastResult().error_)); QVERIFY(!QFileInfo::exists(dir.filePath("out")));
        dialog.ApplyPlan(false); QTRY_VERIFY_WITH_TIMEOUT(!dialog.Busy(), 10000);
        QVERIFY2(dialog.LastResult().error_.isEmpty(), qPrintable(dialog.LastResult().error_)); QCOMPARE(dialog.LastResult().commit_, QString("Committed"));
        QFile file(dir.filePath("out/a")); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), QByteArray("right")); file.close();
        dialog.ApplyPlan(false, true); QTRY_VERIFY_WITH_TIMEOUT(!dialog.Busy(), 10000); QCOMPARE(dialog.LastResult().exitCode_, 0);
        // External changes to a saved plan cannot bypass the choices reviewed in the GUI.
        QFile stored(plan); QVERIFY(stored.open(QIODevice::ReadOnly)); auto document = QJsonDocument::fromJson(stored.readAll()).object(); stored.close();
        auto actions = document["actions"].toArray(); auto item = actions[0].toObject(); item["choice"] = "left"; actions[0] = item; document["actions"] = actions;
        write(plan, QJsonDocument(document).toJson()); dialog.ApplyPlan(false, true); QTRY_VERIFY_WITH_TIMEOUT(!dialog.Busy(), 10000);
        QCOMPARE(dialog.LastResult().error_, QString("DirectoryPlanChanged")); dialog.close();
    }
    void directoryGuiPlanFailureAndChoiceInvalidation()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("l"); r.file2_ = dir.filePath("r");
        QVERIFY(QDir().mkpath(r.file1_)); QVERIFY(QDir().mkpath(r.file2_)); write(r.file1_ + "/a", "left");
        const auto compared = Execute(r, std::make_shared<std::atomic_bool>(false), false); DirectoryMergeDialog dialog(r, compared); dialog.show();
        dialog.Prepare(r.file1_ + "/bad"); QTRY_VERIFY_WITH_TIMEOUT(!dialog.Busy(), 10000); QVERIFY(!dialog.Model()->HasPlan());
        QCOMPARE(dialog.LastResult().error_, QString("DirectoryOutputOverlapsInput"));
        dialog.Prepare(dir.filePath("out")); QTRY_VERIFY_WITH_TIMEOUT(!dialog.Busy(), 10000);
        const auto index = dialog.Model()->index(0, 1); QVERIFY(dialog.Model()->setData(index, "left"));
        dialog.SavePlan(dir.filePath("plan.json")); QTRY_VERIFY_WITH_TIMEOUT(!dialog.Busy(), 10000);
        auto* output = dialog.findChild<QLineEdit*>("directoryOutput"); output->setText(dir.filePath("different-output"));
        dialog.ApplyPlan(true); QVERIFY(!dialog.Busy()); QVERIFY(!QFileInfo::exists(dir.filePath("out"))); output->setText(dir.filePath("out"));
        QVERIFY(dialog.Model()->setData(index, "omit")); dialog.ApplyPlan(true); QVERIFY(!dialog.Busy()); QVERIFY(!QFileInfo::exists(dir.filePath("out")));
        dialog.SavePlan(dir.filePath("changed.json")); QTRY_VERIFY_WITH_TIMEOUT(!dialog.Busy(), 10000);
        write(r.file1_ + "/a", "changed input"); dialog.ApplyPlan(true); QTRY_VERIFY_WITH_TIMEOUT(!dialog.Busy(), 10000);
        QCOMPARE(dialog.LastResult().error_, QString("DirectorySnapshotMismatch")); QVERIFY(!QFileInfo::exists(dir.filePath("out"))); dialog.close();
    }
    void saveRecoveryDialogPreviewRestoreAndMenu()
    {
        QTemporaryDir dir; QString journal; recoveryFixture(dir.path(), journal); QVERIFY(!journal.isEmpty());
        Request request; request.file1_ = dir.filePath("left"); request.file2_ = dir.filePath("right"); request.theme_ = "light";
        write(request.file1_, "left\n"); write(request.file2_, "right\n"); CompareWindow window(request); window.show();
        QTRY_COMPARE_WITH_TIMEOUT(window.findChildren<ScintillaEditBase*>().size(), 2, 10000);
        auto* editor = window.findChild<ScintillaEditBase*>("FILE 1"); QVERIFY(editor);
        editor->setFocus(); editor->send(SCI_INSERTTEXT, 0, reinterpret_cast<sptr_t>("draft-"));
        QTRY_COMPARE(contents(editor), QByteArray("draft-left\n"));
        auto* menuAction = window.findChild<QAction*>("openSaveRecovery"); QVERIFY(menuAction); QTRY_VERIFY(menuAction->isEnabled()); menuAction->trigger();
        auto* dialog = static_cast<SaveRecoveryDialog*>(window.findChild<QDialog*>("saveRecoveryDialog")); QVERIFY(dialog); QPointer<QDialog> lifetime(dialog);
        QTRY_VERIFY_WITH_TIMEOUT(!dialog->Busy(), 10000); auto* apply = dialog->findChild<QPushButton*>("recoveryApply"); QVERIFY(!apply->isEnabled());
        dialog->OpenJournal(journal); QVERIFY(dialog->Busy()); QVERIFY(!apply->isEnabled()); QTRY_VERIFY_WITH_TIMEOUT(!dialog->Busy(), 10000);
        QCOMPARE(dialog->LastResult().outcome_, QString("RecoveryPreview")); QVERIFY(apply->isEnabled()); QVERIFY(!QFileInfo::exists(dir.filePath("destination.txt")));
        QCOMPARE(dialog->findChild<QLineEdit*>("recoveryDestination")->text(), QDir::toNativeSeparators(dir.filePath("destination.txt")));
        const auto stage = dialog->LastResult().saveRecovery_["stage"].toString(); QVERIFY(QFileInfo::exists(stage));
        QTest::qWait(40); QVERIFY(dialog->grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/recovery-light.png"));
        action(window, "Dark")->setChecked(true); QTest::qWait(40); QVERIFY(dialog->grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/recovery-dark.png"));
        QTest::mouseClick(apply, Qt::LeftButton); QTRY_VERIFY_WITH_TIMEOUT(!dialog->Busy(), 10000);
        QVERIFY2(dialog->LastResult().error_.isEmpty(), qPrintable(dialog->LastResult().error_)); QCOMPARE(readBytes(dir.filePath("destination.txt")), QByteArray("original\n"));
        QVERIFY(dialog->LastResult().saveRecovery_["identitiesVerified"].toBool()); QVERIFY(QFileInfo::exists(journal)); QVERIFY(QFileInfo::exists(stage)); QVERIFY(!apply->isEnabled());
        dialog->OpenJournal(journal); QTRY_VERIFY_WITH_TIMEOUT(!dialog->Busy(), 10000); dialog->Recover(); QTRY_VERIFY_WITH_TIMEOUT(!dialog->Busy(), 10000);
        QCOMPARE(readBytes(dir.filePath("destination.txt")), QByteArray("original\n")); QVERIFY(dialog->LastResult().error_.isEmpty());
        dialog->close(); QTRY_VERIFY(lifetime.isNull()); QCOMPARE(contents(editor), QByteArray("draft-left\n")); QCOMPARE(readBytes(request.file1_), QByteArray("left\n"));
        editor->setFocus(); action(window, "실행 취소")->trigger(); QTRY_COMPARE(contents(editor), QByteArray("left\n")); window.close();
    }
    void saveRecoveryDialogRejectsChangedRecordAndDestination()
    {
        QTemporaryDir dir; QString journal; recoveryFixture(dir.path(), journal); QVERIFY(!journal.isEmpty());
        SaveRecoveryDialog dialog({}); dialog.show(); QTRY_VERIFY_WITH_TIMEOUT(!dialog.Busy(), 10000);
        dialog.OpenJournal(journal); QTRY_VERIFY_WITH_TIMEOUT(!dialog.Busy(), 10000); QCOMPARE(dialog.LastResult().outcome_, QString("RecoveryPreview"));
        const auto bytes = readBytes(journal); write(journal, bytes + "{torn");
        dialog.Recover(); QTRY_VERIFY_WITH_TIMEOUT(!dialog.Busy(), 10000); QCOMPARE(dialog.LastResult().error_, QString("SaveRecoveryPreviewChanged"));
        QVERIFY(!QFileInfo::exists(dir.filePath("destination.txt"))); QVERIFY(!dialog.findChild<QPushButton*>("recoveryApply")->isEnabled());
        dialog.OpenJournal(journal); QTRY_VERIFY_WITH_TIMEOUT(!dialog.Busy(), 10000); QVERIFY(dialog.LastResult().warnings_.contains("SaveRecoveryIgnoredTornTail"));
        write(dir.filePath("destination.txt"), "foreign\n"); dialog.Recover(); QTRY_VERIFY_WITH_TIMEOUT(!dialog.Busy(), 10000);
        QCOMPARE(dialog.LastResult().error_, QString("write-recovery-destination-changed")); QCOMPARE(readBytes(dir.filePath("destination.txt")), QByteArray("foreign\n"));
        write(journal, bytes + "bad complete record\n"); dialog.OpenJournal(journal); QTRY_VERIFY_WITH_TIMEOUT(!dialog.Busy(), 10000);
        QCOMPARE(dialog.LastResult().error_, QString("SaveRecoveryCorrupt")); QVERIFY(!dialog.findChild<QPushButton*>("recoveryApply")->isEnabled()); dialog.close();
        write(journal, bytes); Request protectedContext; protectedContext.protectedInputs_ = {dir.filePath("destination.txt")}; SaveRecoveryDialog protectedDialog(protectedContext);
        QTRY_VERIFY_WITH_TIMEOUT(!protectedDialog.Busy(), 10000); protectedDialog.OpenJournal(journal); QTRY_VERIFY_WITH_TIMEOUT(!protectedDialog.Busy(), 10000);
        QCOMPARE(protectedDialog.LastResult().error_, QString("RequestArtifactAlias")); QVERIFY(!protectedDialog.findChild<QPushButton*>("recoveryApply")->isEnabled());
        QCOMPARE(readBytes(dir.filePath("destination.txt")), QByteArray("foreign\n"));
    }
    void saveRecoveryDialogCloseDuringPreview()
    {
        QTemporaryDir dir; QString journal; recoveryFixture(dir.path(), journal); QVERIFY(!journal.isEmpty());
        SaveRecoveryDialog dialog({}); dialog.show(); QTRY_VERIFY_WITH_TIMEOUT(!dialog.Busy(), 10000);
        dialog.OpenJournal(journal); QVERIFY(dialog.Busy()); dialog.close();
        QTRY_VERIFY_WITH_TIMEOUT(!dialog.Busy(), 10000); QTRY_VERIFY(!dialog.isVisible());
        QVERIFY(!QFileInfo::exists(dir.filePath("destination.txt"))); QVERIFY(QFileInfo::exists(journal));
    }
    void directoryFolderStatusIcons()
    {
        DirectoryTreeModel Model; QAbstractItemModelTester Tester(&Model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        const QJsonObject Folder{{"present", true}, {"directory", true}};
        const QJsonObject File{{"present", true}, {"directory", false}};
        QJsonArray Entries;
        for (const auto& Status : {"Equal", "Different", "LeftOnly", "RightOnly", "Error", "Pending", "Conflict", ""})
            Entries.append(QJsonObject{{"path", QString::number(Entries.size())}, {"status", Status},
                {"left", QString(Status) == "RightOnly" ? QJsonObject{} : Folder},
                {"right", QString(Status) == "LeftOnly" ? QJsonObject{} : Folder}});
        Entries.append(QJsonObject{{"path", "type"}, {"status", "TypeConflict"}, {"left", Folder}, {"right", File}});
        Entries.append(QJsonObject{{"path", "base"}, {"status", "BothDeleted"}, {"base", Folder}});
        Model.SetEntries(Entries);
        QList<QImage> Images;
        for (int I = 0; I < 7; ++I)
        {
            const auto Index = Model.ForEntry(I).siblingAtColumn(I == 3 ? 3 : 0);
            const auto Icon = qvariant_cast<QIcon>(Index.data(Qt::DecorationRole)); QVERIFY(!Icon.isNull());
            const auto Image = Icon.pixmap(QSize(16, 16), 1.0).toImage();
            QVERIFY(!Images.contains(Image)); Images.append(Image);
            for (const qreal Dpr : {1.0, 1.5, 2.0}) for (const int Size : {16, 24})
            {
                const auto Pixmap = Icon.pixmap(QSize(Size, Size), Dpr);
                QCOMPARE(Pixmap.size(), QSize(qRound(Size * Dpr), qRound(Size * Dpr)));
                QCOMPARE(Pixmap.devicePixelRatio(), Dpr);
                QCOMPARE(Icon.pixmap(QSize(Size, Size), Dpr, QIcon::Selected).toImage(), Pixmap.toImage());
            }
        }
        QVERIFY(!Model.ForEntry(2).siblingAtColumn(3).data(Qt::DecorationRole).isValid());
        QVERIFY(!Model.ForEntry(3).data(Qt::DecorationRole).isValid());
        QVERIFY(!Model.ForEntry(0).siblingAtColumn(1).data(Qt::DecorationRole).isValid());
        QVERIFY(Model.ForEntry(8).data(Qt::DecorationRole).value<QIcon>().pixmap(16).toImage() !=
            Model.ForEntry(8).siblingAtColumn(3).data(Qt::DecorationRole).value<QIcon>().pixmap(16).toImage());
        QVERIFY(!Model.ForEntry(9).data(Qt::DecorationRole).isValid());
        QVERIFY(!Model.ForEntry(9).siblingAtColumn(6).data(Qt::DecorationRole).value<QIcon>().isNull());
    }
    void directoryFolderStatusPropagation()
    {
        DirectoryTreeModel Model; QAbstractItemModelTester Tester(&Model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        const auto Row = [](const QString& Path, const QString& Status, bool Folder) {
            const QJsonObject Side{{"present", true}, {"directory", Folder}};
            return QJsonObject{{"path", Path}, {"status", Status}, {"left", Side}, {"right", Side}};
        };
        const auto Label = [&] { return Model.ForPath("root").siblingAtColumn(1).data().toString(); };
        Model.SetEntries(QJsonArray{Row("root/sub/file", "Different", false), Row("root", "Equal", true), Row("root/sub", "Equal", true)});
        QCOMPARE(Label(), QString("하위 항목 차이"));
        QVERIFY(Model.ForPath("root").data(Qt::ToolTipRole).toString().contains(Label()));
        const auto ChangedIcon = Model.ForPath("root").data(Qt::DecorationRole).value<QIcon>().cacheKey();
        DirectoryProgress Batch; Batch.rows_.append(Row("root/sub/file", "Error", false)); Model.ApplyProgress(Batch);
        QCOMPARE(Label(), QString("하위 항목 비교 불가"));
        // Late arrival of the parent's own Equal result must not erase child errors.
        Batch.rows_.clear(); Batch.rows_.append(Row("root", "Equal", true)); Model.ApplyProgress(Batch);
        QCOMPARE(Label(), QString("하위 항목 비교 불가"));
        QVERIFY(Model.ForPath("root").data(Qt::DecorationRole).value<QIcon>().cacheKey() != ChangedIcon);
        Batch.rows_.clear(); Batch.rows_.append(Row("root", "Pending", true)); Model.ApplyProgress(Batch);
        QCOMPARE(Label(), QString("하위 항목 비교 불가"));
        Batch.rows_.clear(); Batch.rows_.append(Row("root", "Equal", true)); Model.ApplyProgress(Batch);
        Batch.rows_.clear(); Batch.rows_.append(Row("root/sub/file", "Pending", false)); Model.ApplyProgress(Batch);
        QCOMPARE(Label(), QString("비교 대기"));
        Batch.rows_.clear(); Batch.rows_.append(Row("root/sub/file", "Equal", false)); Model.ApplyProgress(Batch);
        QCOMPARE(Label(), QString("비교 대기")); // Traversal has not completed yet.
        QSignalSpy Changed(&Model, &QAbstractItemModel::dataChanged); Model.FinishProgress();
        QCOMPARE(Label(), QString("동일"));
        QVERIFY(!Model.ForPath("root").data(Qt::FontRole).value<QFont>().bold());
        bool IconNotified = false;
        for (const auto& Signal : Changed) IconNotified |= Signal[2].value<QList<int>>().contains(Qt::DecorationRole);
        QVERIFY(IconNotified);
        Batch.rows_.clear(); Batch.rows_.append(Row("root/sub/file", "Conflict", false)); Model.ApplyProgress(Batch); Model.FinishProgress();
        QCOMPARE(Label(), QString("하위 항목 충돌"));
        Model.SetEntries(QJsonArray{Row("root", "Equal", true)}); QCOMPARE(Label(), QString("동일"));
    }
    void directoryFolderStatusPreview()
    {
        QTemporaryDir Temporary; const auto Evidence = qEnvironmentVariable("HC_FOLDER_ICON_EVIDENCE_DIR", Temporary.path());
        QVERIFY(QDir{}.mkpath(Evidence));
        Result Comparison; Comparison.directoryComplete_ = true; Comparison.completion_ = "Complete";
        const auto Add = [&](const QString& Path, const QString& Status, bool Left = true, bool Right = true, bool Directory = true) {
            const QJsonObject Side{{"present", true}, {"directory", Directory}};
            Comparison.entries_.append(QJsonObject{{"path", Path}, {"status", Status},
                {"left", Left ? Side : QJsonObject{}}, {"right", Right ? Side : QJsonObject{}}});
        };
        Add("01-common", "Equal"); Add("02-src", "Equal"); Add("02-src/widgets", "Equal");
        Add("02-src/widgets/theme.cpp", "Different", true, true, false);
        Add("03-plugins-local", "LeftOnly", true, false); Add("04-plugins-remote", "RightOnly", false, true);
        Add("05-restricted", "Error"); Add("06-pending", "Pending"); Add("07-conflict", "TypeConflict");
        Add("08-parent-error", "Equal"); Add("08-parent-error/locked", "Error");
        DirectoryView View; View.resize(1320, 600); Request Input; Input.file1_ = "D:/Work/ProjectA"; Input.file2_ = "D:/Work/ProjectB";
        View.SetComparison(Input, Comparison); View.show();
        auto* Tree = View.findChild<QTreeView*>("directoryRightTree"); QVERIFY(Tree);
        Tree->setCurrentIndex(Tree->model()->index(1, 3)); Tree->setFocus();
        const auto Dpr = View.devicePixelRatioF();
        const auto Expected = qEnvironmentVariable("HC_UI_EXPECT_DPR"); if (!Expected.isEmpty()) QCOMPARE(Dpr, Expected.toDouble());
        auto& Theme = fm::style::ThemeManager::instance();
        for (const bool Dark : {false, true})
        {
            Theme.setScheme(Dark ? fm::style::ThemeManager::Scheme::Dark : fm::style::ThemeManager::Scheme::Light);
            QTest::qWait(60);
            QVERIFY(View.grab().save(Evidence + QString("/folders-%1-%2.png").arg(Dark ? "dark" : "light").arg(Dpr)));
        }
        View.close();
    }
    void directoryTreeModelContractsAndFiltering()
    {
        DirectoryTreeModel model; QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        DirectoryTreeFilter filter(nullptr); filter.setSourceModel(&model);
        QAbstractItemModelTester proxyTester(&filter, QAbstractItemModelTester::FailureReportingMode::QtTest);
        const auto side = [](QString Path, bool Directory = false) { return QJsonObject{{"path", Path}, {"present", true}, {"directory", Directory}, {"size", "12"}}; };
        QJsonArray entries{
            QJsonObject{{"path", "Src/deep/한글.cpp"}, {"status", "Conflict"}, {"left", side("Src/deep/한글.cpp")}, {"right", side("src/deep/한글.cpp")}},
            QJsonObject{{"path", "src"}, {"status", "NameDifferent"}, {"left", side("Src", true)}, {"right", side("src", true)}},
            QJsonObject{{"path", "src/deep"}, {"status", "TypeConflict"}, {"left", side("Src/deep", true)}, {"right", side("src/deep")}},
            QJsonObject{{"path", "only.txt"}, {"status", "LeftOnly"}, {"left", side("only.txt")}},
            QJsonObject{{"path", "same.txt"}, {"status", "Equal"}, {"left", side("same.txt")}, {"right", side("same.txt")}}
        };
        model.SetEntries(entries); QCOMPARE(model.rowCount(), 3);
        const auto src = model.ForEntry(1), deep = model.ForEntry(2), child = model.ForEntry(0);
        QCOMPARE(model.parent(child), deep); QCOMPARE(model.parent(deep), src); QCOMPARE(model.rowCount(src), 1);
        QCOMPARE(src.data().toString(), QString("Src")); QCOMPARE(src.siblingAtColumn(3).data().toString(), QString("src"));
        QCOMPARE(model.ForEntry(3).siblingAtColumn(4).data().toString(), QString("없음"));
        QCOMPARE(deep.siblingAtColumn(2).data().toString(), QString("폴더")); QCOMPARE(deep.siblingAtColumn(5).data().toString(), QString("12 B"));
        filter.SetQuery("한글", 2); QCOMPARE(filter.rowCount(), 1); QCOMPARE(filter.rowCount(filter.index(0, 0)), 1);
        QVERIFY(filter.mapFromSource(child).isValid()); QCOMPARE(model.VisibleEntries(), 1);
        QCOMPARE(model.NextDifference({}, 1), child); QCOMPARE(model.NextDifference(child, -1), child);
        filter.SetQuery("missing", 0); QCOMPARE(filter.rowCount(), 0); QVERIFY(!model.NextDifference({}, 1).isValid());
        filter.SetQuery({}, 0); model.SetEntries({}); QCOMPARE(filter.rowCount(), 0);
    }
    void directoryCtrlClickPairsFiles()
    {
        QTemporaryDir Dir;
        Request Input; Input.mode_ = "directory";
        Input.file1_ = Dir.filePath("left"); Input.file2_ = Dir.filePath("right"); Input.base_ = Dir.filePath("base");
        Input.inputEncodings_ = {"CP949", "UTF-8", "UTF-16LE"};
        for (const auto& Root : {Input.file1_, Input.file2_, Input.base_}) {
            QVERIFY(QDir().mkpath(Root + "/src"));
            write(Root + "/both.txt", "shared");
        }
        write(Input.file1_ + "/src/old.txt", "left");
        write(Input.file2_ + "/new.txt", "right");
        DirectoryView View;
        View.resize(1300, 720); View.SetComparison(Input, Execute(Input, std::make_shared<std::atomic_bool>(false), false));
        View.show(); View.activateWindow();
        auto* Left = View.findChild<QTreeView*>("directoryLeftTree");
        auto* Right = View.findChild<QTreeView*>("directoryRightTree");
        auto* Model = static_cast<DirectoryTreeModel*>(View.findChild<QAbstractItemModel*>("directoryTreeModel"));
        auto* Proxy = qobject_cast<QSortFilterProxyModel*>(Left->model());
        auto* Open = View.findChild<QPushButton*>("directoryOpenFile");
        auto* Plan = View.findChild<QPushButton*>("directoryMergePlan");
        auto* Query = View.findChild<QLineEdit*>("directoryQuery");
        Request Child; int Opened = 0;
        View.open_ = [&](Request Next) { Child = std::move(Next); ++Opened; };
        const auto Click = [&](QTreeView* Tree, const QString& Path, Qt::KeyboardModifiers Keys = {}) {
            const auto Index = Proxy->mapFromSource(Model->ForPath(Path)).siblingAtColumn(Tree == Left ? 0 : 3);
            QVERIFY(Index.isValid());
            Tree->scrollTo(Index); const auto Rect = Tree->visualRect(Index); QVERIFY(Rect.isValid());
            QTest::mouseClick(Tree->viewport(), Qt::LeftButton, Keys, Rect.center());
        };
        const auto Selected = [](QTreeView* Tree) {
            const auto Rows = Tree->selectionModel()->selectedRows();
            return Rows.size() == 1 ? Rows.first().data(DirectoryTreeModel::PathRole).toString() : QString{};
        };
        QTRY_VERIFY(View.isActiveWindow());
        Click(Left, "src/old.txt");
        QCOMPARE(Selected(Left), QString("src/old.txt")); QCOMPARE(Selected(Right), Selected(Left));
        Click(Right, "new.txt", Qt::ControlModifier);
        QCOMPARE(Selected(Left), QString("src/old.txt")); QCOMPARE(Selected(Right), QString("new.txt"));
        QVERIFY(Open->isEnabled()); QVERIFY(!Plan->isEnabled());
        QVERIFY(!View.findChild<QAction*>("directoryDeleteLeft")->isEnabled());
        QTest::keyClick(Right, Qt::Key_Return);
        QCOMPARE(Opened, 1); QCOMPARE(Child.file1_, Input.file1_ + "/src/old.txt"); QCOMPARE(Child.file2_, Input.file2_ + "/new.txt");
        QVERIFY(Child.base_.isEmpty() && Child.file3_.isEmpty() && !Child.nextDifferenceFile_);
        QVERIFY(!Child.allowMissingInputs_[0] && !Child.allowMissingInputs_[1]);
        QCOMPARE(Child.inputEncodings_[0], QString("CP949")); QCOMPARE(Child.inputEncodings_[1], QString("UTF-8"));
        const auto Compared = Execute(Child, std::make_shared<std::atomic_bool>(false), false);
        QCOMPARE(Compared.exitCode_, 1); QCOMPARE(Compared.inputs_.size(), 2);
        QCOMPARE(Compared.inputs_.at(0).raw_, QByteArray("left")); QCOMPARE(Compared.inputs_.at(1).raw_, QByteArray("right"));
        Click(Left, "both.txt", Qt::ControlModifier);
        QCOMPARE(Selected(Left), QString("both.txt")); QCOMPARE(Selected(Right), QString("new.txt"));
        Open->click(); QCOMPARE(Opened, 2); QCOMPARE(Child.file1_, Input.file1_ + "/both.txt"); QCOMPARE(Child.file2_, Input.file2_ + "/new.txt");
        Click(Right, "new.txt");
        QCOMPARE(Selected(Left), QString("new.txt")); QCOMPARE(Selected(Right), Selected(Left)); QVERIFY(Plan->isEnabled());
        Open->click(); QVERIFY(Child.allowMissingInputs_[0]);
        Click(Left, "src", Qt::ControlModifier); QVERIFY(!Open->isEnabled());
        Click(Left, "new.txt", Qt::ControlModifier); QVERIFY(!Open->isEnabled());
        Click(Left, "src/old.txt", Qt::ControlModifier); QVERIFY(Open->isEnabled());
        Query->setText("new"); Query->clear();
        QCOMPARE(Selected(Left), QString("src/old.txt")); QCOMPARE(Selected(Right), QString("new.txt"));
        QTest::keyClick(Left, Qt::Key_Escape); QVERIFY(!Open->isEnabled());
        Click(Left, "src/old.txt", Qt::ControlModifier);
        QVERIFY(Selected(Right).isEmpty()); QVERIFY(!Open->isEnabled());
        Click(Right, "new.txt", Qt::ControlModifier); QVERIFY(Open->isEnabled());
        Click(Left, "both.txt"); QCOMPARE(Selected(Left), Selected(Right));
        Open->click(); QCOMPARE(Child.base_, Input.base_ + "/both.txt");
    }
    void directoryCtrlClickDuringScan()
    {
        DirectoryView View; View.resize(1650, 680);
        Request Input; Input.file1_ = "C:/one"; Input.file2_ = "C:/two"; Input.file3_ = "C:/three";
        Input.directoryPair_ = {1, 2}; Input.readOnlyInputs_ = true; Input.inputEncodings_[2] = "CP949";
        Input.directoryProgress_ = std::make_shared<DirectoryProgressChannel>();
        View.BeginComparison(Input); View.show();
        auto* Middle = View.findChild<QTreeView*>("directoryRightTree");
        auto* Last = View.findChild<QTreeView*>("directoryThirdTree");
        auto* Open = View.findChild<QPushButton*>("directoryOpenFile");
        DirectoryProgress Batch; Batch.phase_ = "scan"; Batch.side_ = -2;
        DirectoryRow A; A.path_ = "z.txt"; A.statuses_[0] = 18; A.sides_[1] = {"Z.txt", 1, 0, true};
        DirectoryRow B; B.path_ = "a.txt"; B.statuses_[0] = 18; B.sides_[2] = {"a.txt", 1, 0, true};
        Batch.rows_.append(A); Batch.rows_.append(B); View.ApplyProgress(Batch);
        Request Child; View.open_ = [&](Request Next) { Child = std::move(Next); };
        QTest::qWait(30);
        QTest::mouseClick(Last->viewport(), Qt::LeftButton, {}, Last->visualRect(Last->model()->index(1, 6)).center());
        QTest::mouseClick(Middle->viewport(), Qt::LeftButton, Qt::ControlModifier, Middle->visualRect(Middle->model()->index(0, 3)).center());
        QVERIFY(Open->isEnabled()); Open->click();
        QCOMPARE(Child.file1_, QString("C:/two/Z.txt")); QCOMPARE(Child.file2_, QString("C:/three/a.txt"));
        QVERIFY(Child.readOnlyInputs_); QCOMPARE(Child.inputEncodings_[1], QString("CP949"));
        QCOMPARE(Input.directoryProgress_->TakePriorities(), QStringList({"z.txt", "a.txt"}));
        Batch.phase_ = "compare"; Batch.side_ = -1;
        Batch.rows_[0].statuses_[0] = 17; View.ApplyProgress(Batch); QVERIFY(!Open->isEnabled());
        Batch.rows_[0].statuses_[0] = 2; Batch.rows_[0].sides_[1].reparse_ = true;
        View.ApplyProgress(Batch); QVERIFY(!Open->isEnabled());
        Batch.rows_[0].sides_[1].reparse_ = false; Batch.rows_[1].statuses_[0] = 2;
        View.ApplyProgress(Batch); QVERIFY(Open->isEnabled());
        DirectoryProgress End; End.phase_ = "validate"; View.ApplyProgress(End);
        Result Done; Done.completion_ = "Complete"; Done.entries_ = Batch.rows_;
        View.SetComparison(Input, Done); Child = {}; Open->click();
        QCOMPARE(Child.file1_, QString("C:/two/Z.txt")); QCOMPARE(Child.file2_, QString("C:/three/a.txt"));
        View.findChild<QComboBox*>("directoryPairSelector")->setCurrentIndex(0);
        QVERIFY(!Open->isEnabled());
    }
    void directoryTreesSynchronizeAndOpenFiles()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.base_ = dir.filePath("base"); r.theme_ = "light";
        for (const auto& root : {r.file1_, r.file2_, r.base_}) { QVERIFY(QDir{}.mkpath(root + "/src/nested")); write(root + "/same.txt", "same"); }
        for (int i = 0; i < 100; ++i)
        {
            const auto name = QString("/src/nested/file%1.cpp").arg(i, 3, 10, QChar('0'));
            write(r.file1_ + name, "left"); write(r.file2_ + name, "right"); write(r.base_ + name, "base");
        }
        write(r.file1_ + "/only-left.txt", "left"); write(r.file2_ + "/only-right.txt", "right");
        CompareWindow window(r); window.resize(1350, 800); window.show();
        auto* left = window.findChild<QTreeView*>("directoryLeftTree"); auto* right = window.findChild<QTreeView*>("directoryRightTree");
        QTRY_VERIFY_WITH_TIMEOUT(left->isVisible() && left->model()->rowCount() == 4 && window.findChild<QLabel*>("compareStatus")->text().startsWith("디렉터리 비교"), 10000);
        QCOMPARE(left->model(), right->model()); auto* model = left->model();
        const auto src = model->index(0, 0), nested = model->index(0, 0, src);
        QCOMPARE(src.data().toString(), QString("src"));
        left->collapse(src); QTRY_VERIFY(!right->isExpanded(src)); right->expand(src); QTRY_VERIFY(left->isExpanded(src));
        right->expand(nested); QTRY_VERIFY(left->isExpanded(nested));
        const auto target = model->index(50, 3, nested); right->setCurrentIndex(target); right->scrollTo(target);
        QTRY_COMPARE(left->currentIndex().data(DirectoryTreeModel::PathRole), target.data(DirectoryTreeModel::PathRole));
        QTRY_COMPARE(left->verticalScrollBar()->value(), right->verticalScrollBar()->value());
        QTest::mouseClick(left->viewport(), Qt::LeftButton, Qt::ControlModifier, left->visualRect(target.siblingAtColumn(0)).center());
        const int Scroll = left->verticalScrollBar()->value();
        right->verticalScrollBar()->setValue(0);
        QCOMPARE(left->verticalScrollBar()->value(), Scroll);
        QVERIFY(Scroll > 0);
        QTest::mouseClick(left->viewport(), Qt::LeftButton, {}, left->visualRect(target.siblingAtColumn(0)).center());
        QTRY_COMPARE(right->verticalScrollBar()->value(), left->verticalScrollBar()->value());
        QCOMPARE(left->visualRect(target.siblingAtColumn(0)).y(), right->visualRect(target).y());
        right->setFocus(); QTest::keyClick(right, Qt::Key_Down);
        QTRY_COMPARE(left->currentIndex().data(DirectoryTreeModel::PathRole), right->currentIndex().data(DirectoryTreeModel::PathRole));
        auto* view = static_cast<DirectoryView*>(window.findChild<QWidget*>("directoryView")); Request child; view->open_ = [&](Request Input) { child = std::move(Input); };
        auto* open = window.findChild<QPushButton*>("directoryOpenFile"); QVERIFY(open->isEnabled()); QTest::mouseClick(open, Qt::LeftButton);
        QCOMPARE(child.file1_, r.file1_ + "/src/nested/file051.cpp"); QCOMPARE(child.base_, r.base_ + "/src/nested/file051.cpp");
        child = {}; right->setFocus(); QTest::keyClick(right, Qt::Key_Return); QCOMPARE(child.file1_, r.file1_ + "/src/nested/file051.cpp");
        auto* query = window.findChild<QLineEdit*>("directoryQuery"); query->setText("only-left"); view->NavigateDifference(1); QVERIFY(open->isEnabled());
        QTest::mouseClick(open, Qt::LeftButton); QVERIFY(child.allowMissingInputs_[1]); QCOMPARE(child.file2_, r.file2_ + "/only-left.txt");
        QCOMPARE(right->currentIndex().siblingAtColumn(4).data().toString(), QString("없음"));
        query->clear(); left->collapseAll(); view->NavigateDifference(1); QVERIFY(left->currentIndex().isValid());
        query->setText("file099"); auto* status = window.findChild<QComboBox*>("directoryStatusFilter"); status->setCurrentIndex(2);
        view->NavigateDifference(1); QCOMPARE(left->currentIndex().data().toString(), QString("file099.cpp"));
        QVERIFY(left->isExpanded(left->currentIndex().parent())); QVERIFY(right->isExpanded(right->currentIndex().parent()));
        auto* mode = window.findChild<QComboBox*>("directoryViewMode"); mode->setCurrentIndex(1);
        auto* table = window.findChild<QTableView*>("directoryTable"); QCOMPARE(table->currentIndex().data().toString(), QString("src\\nested\\file099.cpp"));
        mode->setCurrentIndex(0); QCOMPARE(left->currentIndex().data().toString(), QString("file099.cpp"));
        query->clear(); status->setCurrentIndex(0); left->collapse(model->index(0, 0, model->index(0, 0))); left->verticalScrollBar()->setValue(0);
        QTest::qWait(50); QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/directory-tree-light.png"));
        action(window, "Dark")->setChecked(true); QTest::qWait(50);
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/directory-tree-dark.png")); window.close();
    }
    void directoryRowsDoubleClickToggleBothTrees()
    {
        QTemporaryDir dir; Request request; request.mode_ = "directory"; request.file1_ = dir.filePath("left"); request.file2_ = dir.filePath("right");
        for (const auto& root : {request.file1_, request.file2_}) { QVERIFY(QDir().mkpath(root + "/folder/nested")); write(root + "/folder/file.txt", "content\n"); }
        const auto comparison = Execute(request, std::make_shared<std::atomic_bool>(false), false);
        DirectoryView view; view.SetComparison(request, comparison); view.resize(1300, 700); view.show(); int opened = 0; view.open_ = [&](Request) { ++opened; };
        auto* left = view.findChild<QTreeView*>("directoryLeftTree"); auto* right = view.findChild<QTreeView*>("directoryRightTree"); QVERIFY(left); QVERIFY(right);
        const auto branch = left->model()->index(0, 0); QCOMPARE(branch.data(DirectoryTreeModel::PathRole).toString(), QString("folder"));
        left->collapse(branch); QVERIFY(!right->isExpanded(branch));
        const auto click = [&](QTreeView* Tree, int Column) { const auto item = branch.siblingAtColumn(Column); Tree->scrollTo(item); Tree->setFocus(); QTest::qWait(30); const auto point = Tree->visualRect(item).center(); QTest::mouseClick(Tree->viewport(), Qt::LeftButton, {}, point); QTest::mouseDClick(Tree->viewport(), Qt::LeftButton, {}, point); };
        click(left, 0); QTRY_VERIFY(left->isExpanded(branch)); QVERIFY(right->isExpanded(branch)); QCOMPARE(opened, 0);
        click(right, 4); QTRY_VERIFY(!left->isExpanded(branch)); QVERIFY(!right->isExpanded(branch));
        click(right, 3); QTRY_VERIFY(left->isExpanded(branch)); QVERIFY(right->isExpanded(branch));
        click(left, 2); QTRY_VERIFY(!left->isExpanded(branch)); QVERIFY(!right->isExpanded(branch));
        click(right, 5); QTRY_VERIFY(left->isExpanded(branch)); QVERIFY(right->isExpanded(branch));
        const auto row = left->visualRect(branch); QTest::mouseClick(left->viewport(), Qt::LeftButton, {}, QPoint(row.left() - left->indentation() / 2, row.center().y())); QTRY_VERIFY(!left->isExpanded(branch)); QVERIFY(!right->isExpanded(branch));
        click(left, 0); QTRY_VERIFY(left->isExpanded(branch));
        const auto file = left->model()->index(1, 0, branch); QCOMPARE(file.data(DirectoryTreeModel::PathRole).toString(), QString("folder/file.txt"));
        left->scrollTo(file); const auto point = left->visualRect(file).center(); QTest::mouseClick(left->viewport(), Qt::LeftButton, {}, point); QTest::mouseDClick(left->viewport(), Qt::LeftButton, {}, point); QTRY_COMPARE(opened, 1);
    }
    void directoryOneSidedFileMergesIntoEmptyDocument()
    {
        for (int missing = 0; missing < 2; ++missing)
        {
            QTemporaryDir dir; Request r; r.mode_ = "directory"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right");
            QVERIFY(QDir{}.mkpath(r.file1_)); QVERIFY(QDir{}.mkpath(r.file2_));
            const auto source = (missing ? r.file1_ : r.file2_) + "/nested"; QVERIFY(QDir{}.mkpath(source)); write(source + "/new.txt", "whole file\n");
            const auto comparison = Execute(r, std::make_shared<std::atomic_bool>(false), false); QCOMPARE(comparison.completion_, QString("Complete"));
            DirectoryView view; view.SetComparison(r, comparison); view.show(); Request child;
            view.open_ = [&](Request input) { child = std::move(input); };
            view.findChild<QLineEdit*>("directoryQuery")->setText("new.txt"); view.NavigateDifference(1); view.OpenCurrent();
            QVERIFY(child.allowMissingInputs_[missing]); const auto destination = missing ? child.file2_ : child.file1_;
            QVERIFY(!QFileInfo::exists(destination));
            CompareWindow window(child); window.resize(1100, 650); window.show(); QTRY_VERIFY(window.findChild<ChunkGutter*>());
            auto* target = window.findChild<ScintillaEditBase*>(missing ? "FILE 2" : "FILE 1"); QVERIFY(target); QCOMPARE(contents(target), QByteArray{});
            auto* gutter = window.findChild<ChunkGutter*>(); const auto name = QString("chunk1_action%1").arg(1 - missing);
            QTRY_VERIFY(gutter->findChild<QToolButton*>(name)); QTRY_VERIFY(gutter->findChild<QToolButton*>(name)->isVisible());
            QTest::mouseClick(gutter->findChild<QToolButton*>(name), Qt::LeftButton); QCOMPARE(contents(target), QByteArray("whole file\n"));
            QVERIFY(!QFileInfo::exists(destination)); target->send(SCI_UNDO); QCOMPARE(contents(target), QByteArray{}); target->send(SCI_REDO);
            auto* save = window.findChild<QAction*>(QString("saveInput%1").arg(missing + 1)); QTRY_VERIFY(save->isEnabled()); save->trigger();
            QTRY_VERIFY(QFileInfo::exists(destination)); QTRY_COMPARE(target->send(SCI_GETMODIFY), 0);
            QFile created(destination); QVERIFY(created.open(QIODevice::ReadOnly)); QCOMPARE(created.readAll(), QByteArray("whole file\n"));
            QTRY_COMPARE(window.ExitCode(), 0); window.close(); view.close();
        }
    }
    void extendedFindAcrossPanelsAndRegex()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("a"); r.file2_ = dir.filePath("b");
        write(r.file1_, QString("가 123\nleft 45\n").toUtf8()); write(r.file2_, "right 67\n");
        CompareWindow window(r); window.resize(1400, 850); window.show(); QTRY_VERIFY(window.findChild<ScintillaEditBase*>("FILE 2"));
        auto* first = window.findChild<ScintillaEditBase*>("FILE 1"); auto* second = window.findChild<ScintillaEditBase*>("FILE 2");
        auto* bar = window.findChild<FindBar*>(); auto* query = bar->findChild<QLineEdit*>("compareFindText"); auto* scope = bar->findChild<QComboBox*>("compareFindScope");
        auto* regex = bar->findChild<QCheckBox*>("compareFindRegex"); auto* feedback = bar->findChild<QLabel*>("compareFindFeedback"); auto* rows = window.findChild<QTreeWidget*>("compareFindResults");
        bar->Open(); scope->setCurrentIndex(2); regex->setChecked(true); query->setText("\\d+"); bar->FindAll();
        QTRY_COMPARE_WITH_TIMEOUT(feedback->text(), QString("3건 찾음"), 10000); QCOMPARE(rows->topLevelItemCount(), 3);
        QCOMPARE(rows->topLevelItem(0)->data(0, Qt::UserRole).toLongLong(), qint64(4)); QCOMPARE(rows->topLevelItem(2)->text(3), QString("FILE 2"));
        rows->setCurrentItem(rows->topLevelItem(2)); QTest::keyClick(rows, Qt::Key_Return); QTRY_COMPARE(second->send(SCI_GETSELECTIONSTART), sptr_t(6));
        QCOMPARE(scope->currentIndex(), 2); QCOMPARE(rows->topLevelItemCount(), 3);
        query->setText("["); bar->FindAll(); QTRY_VERIFY_WITH_TIMEOUT(feedback->text().contains("InvalidSearchExpression"), 10000);
        scope->setCurrentIndex(0); first->send(SCI_SETSEL, 0, 0); query->setText("^"); bar->Find(false);
        QTRY_COMPARE_WITH_TIMEOUT(feedback->text(), QString("찾음"), 10000); QCOMPARE(first->send(SCI_GETSELECTIONSTART), sptr_t(0));
        bar->Find(false); QTRY_VERIFY_WITH_TIMEOUT(first->send(SCI_GETSELECTIONSTART) > 0, 10000);
        regex->setChecked(false); query->setText("right"); scope->setCurrentIndex(2); bar->FindAll();
        QTRY_COMPARE_WITH_TIMEOUT(feedback->text(), QString("1건 찾음"), 10000);
        QVERIFY(!first->send(SCI_GETMODIFY)); QVERIFY(!second->send(SCI_GETMODIFY));
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/extended-search.png")); window.close();
    }
    void directoryTextPolicySwitchAndFilter()
    {
        QTemporaryDir dir; Request r; r.mode_ = "directory"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.directory_.level_ = "text";
        QVERIFY(QDir().mkpath(r.file1_)); QVERIFY(QDir().mkpath(r.file2_)); write(r.file1_ + "/a.txt", "same\n"); write(r.file2_ + "/a.txt", QByteArray::fromHex("efbbbf") + "same\n");
        CompareWindow window(r); window.resize(1400, 850); window.show();
        auto* tree = window.findChild<QTreeView*>("directoryLeftTree"); auto* level = window.findChild<QComboBox*>("directoryComparisonLevel");
        QTRY_COMPARE(window.ExitCode(), 0); QTRY_VERIFY(level->isEnabled()); QCOMPARE(level->currentData().toString(), QString("text"));
        QVERIFY(tree->model()->index(0, 1).data().toString().contains("인코딩/BOM"));
        auto* filter = window.findChild<QComboBox*>("directoryStatusFilter"); filter->setCurrentIndex(1); QCOMPARE(tree->model()->rowCount(), 0);
        filter->setCurrentIndex(0); level->setCurrentIndex(level->findData("bytes")); QTRY_COMPARE(window.ExitCode(), 1);
        QTRY_VERIFY(level->isEnabled()); QCOMPARE(tree->model()->index(0, 1).data().toString(), QString("다름"));
        level->setCurrentIndex(level->findData("text")); QTRY_COMPARE(window.ExitCode(), 0); QTRY_VERIFY(level->isEnabled());
        QVERIFY(window.findChild<QAction*>("encoding2_CP949")->isEnabled());
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/directory-text-policy.png")); window.close();
    }
    void initialEqualComparisonNotice_data()
    {
        QTest::addColumn<bool>("Folder");
        QTest::newRow("files") << false;
        QTest::newRow("folders") << true;
    }
    void initialEqualComparisonNotice()
    {
        QFETCH(bool, Folder);
        QTemporaryDir Temp;
        Request Input;
        Input.file1_ = Temp.filePath("left.txt");
        Input.file2_ = Temp.filePath("right.txt");
        for (const auto& Path : {Input.file1_, Input.file2_}) {
            if (Folder) QVERIFY(QDir().mkpath(Path));
            write(Folder ? Path + "/data.txt" : Path, "same");
        }
        CompareWindow Window(Input);
        Window.show();
        QTRY_VERIFY(Window.findChild<QMessageBox*>());
        auto* Notice = Window.findChild<QMessageBox*>();
        QVERIFY(Notice->text().contains("동일"));
        Notice->accept();
        QTRY_VERIFY(!Window.findChild<QMessageBox*>());
        action(Window, "다시 비교")->trigger();
        QTRY_COMPARE(Window.ExitCode(), 0);
        QVERIFY(!Window.findChild<QMessageBox*>());
        write(Folder ? Input.file2_ + "/data.txt" : Input.file2_, "changed");
        CompareWindow Different(Input);
        Different.show();
        QTRY_COMPARE(Different.ExitCode(), 1);
        QVERIFY(!Different.findChild<QMessageBox*>());
    }
    void directoryWindowKeepsStreamedModelAtCompletion()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left"); request.file2_ = dir.filePath("right");
        QVERIFY(QDir().mkpath(request.file1_ + "/src")); QVERIFY(QDir().mkpath(request.file2_ + "/src"));
        for (int i = 0; i < 2000; ++i)
        { const auto name = QString("/src/file%1.txt").arg(i, 5, 10, QChar('0')); write(request.file1_ + name, "left"); write(request.file2_ + name, "right"); }
        CompareWindow window(request); window.show(); auto* tree = window.findChild<QTreeView*>("directoryLeftTree");
        auto* status = window.findChild<QLabel*>("compareStatus");
        QTRY_VERIFY_WITH_TIMEOUT(tree->isVisible(), 10000); QVERIFY(status->text().contains("중"));
        auto* model = static_cast<DirectoryTreeModel*>(window.findChild<QAbstractItemModel*>("directoryTreeModel"));
        QSignalSpy resets(model, &QAbstractItemModel::modelReset);
        // Let the bounded progress queue hold the worker past the former one-minute deadline.
        if (qEnvironmentVariableIsSet("HC_COMPARE_TEST_LONG_DIRECTORY")) QTest::qSleep(61000);
        const QPersistentModelIndex selected(tree->model()->index(0, 0)); tree->setCurrentIndex(selected); tree->expand(selected);
        QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith("디렉터리 비교"), 15000);
        QCOMPARE(resets.size(), 0); QVERIFY(selected.isValid()); QCOMPARE(tree->currentIndex(), QModelIndex(selected)); QVERIFY(tree->isExpanded(selected));
        QCOMPARE(model->VisibleEntries(), 2001); window.close();
    }
    void directoryStreamingCompletionNavigationOrder()
    {
        DirectoryTreeModel model; QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        DirectoryProgress batch;
        for (const auto& path : {QString("a"), QString("b"), QString("b/y"), QString("a/x")})
        {
            const bool folder = !path.contains('/'); batch.rows_.append(QJsonObject{{"path", path}, {"status", folder ? "Equal" : "Different"},
                {"left", QJsonObject{{"present", true}, {"directory", folder}}}, {"right", QJsonObject{{"present", true}, {"directory", folder}}}});
        }
        model.ApplyProgress(batch); model.FinishProgress();
        const auto first = model.NextDifference({}, 1); QCOMPARE(first.data(DirectoryTreeModel::PathRole).toString(), QString("a/x"));
        const auto second = model.NextDifference(first, 1); QCOMPARE(second.data(DirectoryTreeModel::PathRole).toString(), QString("b/y"));
        QCOMPARE(model.NextDifference(second, -1), first);
    }
    void compareInteractionBenchmark()
    {
        if (!qEnvironmentVariableIsSet("HC_COMPARE_UX_BENCH")) QSKIP("Opt-in local comparison latency measurement");
        QTemporaryDir Dir;
        Request Text, Folders;
        Text.file1_ = Dir.filePath("a.txt"); Text.file2_ = Dir.filePath("b.txt");
        auto Bytes = lines(0, 100000); write(Text.file1_, Bytes); Bytes[2] = 'Z'; write(Text.file2_, Bytes);
        Folders.mode_ = "directory"; Folders.file1_ = Dir.filePath("l"); Folders.file2_ = Dir.filePath("r");
        QVERIFY(QDir().mkpath(Folders.file1_) && QDir().mkpath(Folders.file2_));
        for (int I = 0; I < 4096; ++I) {
            const auto Path = QString("/%1.txt").arg(I);
            write(Folders.file1_ + Path, "abc"); write(Folders.file2_ + Path, I % 16 ? "abc" : "abd");
        }
        for (const auto& Input : {Text, Folders})
        {
            QVector<qint64> Starts, Ends, Gaps, Paints;
            for (int Run = 0; Run <= 20; ++Run)
            {
                CompareWindow Window(Input); Window.resize(1350, 800); Window.show();
                auto* Cancel = action(Window, "취소"); QVERIFY(Cancel);
                auto* Model = Window.findChild<QAbstractItemModel*>("directoryTreeModel");
                auto* Tree = Window.findChild<QTreeView*>("directoryLeftTree");
                qint64 First = -1, Last = 0, End = -1;
                QElapsedTimer Time; Time.start();
                QTimer Tick; Tick.setTimerType(Qt::PreciseTimer);
                connect(Cancel, &QAction::changed, &Tick, [&] { if (!Cancel->isEnabled()) End = Time.elapsed(); });
                connect(Model, &QAbstractItemModel::rowsInserted, &Tick, [&] { if (First < 0) First = Time.elapsed(); });
                int Samples = 0;
                connect(&Tick, &QTimer::timeout, &Tick, [&] {
                    const auto Now = Time.elapsed();
                    if (Run) Gaps.append(Now - Last);
                    Last = Now;
                    auto* Preview = Window.findChild<QPlainTextEdit*>("comparePreviewText0");
                    if (First < 0 && Preview) First = Now;
                    if (First < 0 || End >= 0 || ++Samples % 10 != 0) return;
                    auto* Target = Preview ? static_cast<QAbstractScrollArea*>(Preview) : static_cast<QAbstractScrollArea*>(Tree);
                    if (!Target->isVisible()) return;
                    QTest::keyClick(Target, Samples % 20 ? Qt::Key_Down : Qt::Key_Up);
                    Target->viewport()->repaint();
                    if (Run) Paints.append(Time.elapsed() - Now);
                });
                Tick.start(10);
                QVERIFY(QTest::qWaitFor([&] {return End >= 0;}, 60000));
                const auto Ready = Time.elapsed(); QTest::qWait(40); Tick.stop();
                QCOMPARE(Window.ExitCode(), 1); QVERIFY(First >= 0);
                if (Run) { Starts.append(First); Ends.append(Ready); }
                else qInfo("cold %s first=%lld ready=%lld", qPrintable(Input.mode_), First, Ready);
                Window.close();
            }
            for (auto* Set : {&Starts, &Ends, &Gaps, &Paints}) { QVERIFY(!Set->isEmpty()); std::sort(Set->begin(), Set->end()); }
            qInfo("20 runs %s first=%lld ready=%lld gap95=%lld max=%lld keyRepaint95=%lld samples=%lld", qPrintable(Input.mode_),
                (Starts[9]+Starts[10])/2, (Ends[9]+Ends[10])/2, Gaps[Gaps.size()*95/100], Gaps.back(), Paints[Paints.size()*95/100], Gaps.size());
        }
    }
    void stagedTextKeepsPreviewSelection()
    {
        QTemporaryDir Dir;
        Request Input; Input.file1_ = Dir.filePath("a.txt"); Input.file2_ = Dir.filePath("b.txt");
        auto Text = lines(0, 100000);
        Text.prepend(QByteArray::fromStdString("가나다\r\n"));
        write(Input.file1_, Text); Text[100] = 'q'; write(Input.file2_, Text);
        CompareWindow Window(Input); Window.show();
        auto* Cancel = action(Window, "취소");
        QTRY_VERIFY_WITH_TIMEOUT(Window.findChild<QPlainTextEdit*>("comparePreviewText0"), 10000);
        auto* Preview = Window.findChild<QPlainTextEdit*>("comparePreviewText0");
        QTextCursor Cursor(Preview->document());
        Cursor.setPosition(1); Cursor.setPosition(5, QTextCursor::KeepAnchor); Preview->setTextCursor(Cursor);
        Preview->verticalScrollBar()->setValue(80);
        QTRY_VERIFY_WITH_TIMEOUT(!Cancel->isEnabled(), 15000);
        auto* Editor = Window.findChild<ScintillaEditBase*>("FILE 1"); QVERIFY(Editor);
        QCOMPARE(Editor->send(SCI_GETSELECTIONSTART), sptr_t(3));
        QCOMPARE(Editor->send(SCI_GETSELECTIONEND), sptr_t(12));
        QCOMPARE(Editor->send(SCI_GETFIRSTVISIBLELINE), sptr_t(80));
        QCOMPARE(Editor->send(SCI_GETLENGTH), sptr_t(Text.size()));
        QVERIFY(!Editor->send(SCI_CANUNDO)); QVERIFY(!Editor->send(SCI_GETMODIFY));
        Window.close();
    }
    void denseChangeRowsNavigate()
    {
        QTemporaryDir Dir;
        Request Input; Input.file1_ = Dir.filePath("a.txt"); Input.file2_ = Dir.filePath("b.txt");
        auto Text = lines(0, 8000); write(Input.file1_, Text);
        for (int I = 0, Pos = 0; I < 8000; ++I) {
            if (I % 10 == 0) Text[Pos] = 'z';
            Pos = int(Text.indexOf('\n', Pos)) + 1;
        }
        write(Input.file2_, Text);
        CompareWindow Window(Input); Window.show();
        auto* Rows = Window.findChild<QTableView*>("compareChangeRows"); QVERIFY(Rows);
        QTRY_COMPARE_WITH_TIMEOUT(Rows->model()->rowCount(), 800, 15000);
        Rows->setCurrentIndex(Rows->model()->index(798, 0));
        action(Window, "다음 차이")->trigger();
        QCOMPARE(Rows->currentIndex().row(), 799);
        QCOMPARE(Rows->model()->index(799, 1).data().toString(), QString("7991"));
        Window.close();
    }
    void streamingFilterAndPriority()
    {
        DirectoryView View; View.resize(1250, 750); Request Input;
        Input.readOnlyInputs_ = true;
        Input.directoryProgress_ = std::make_shared<DirectoryProgressChannel>();
        View.BeginComparison(Input); View.show();
        auto* Tree = View.findChild<QTreeView*>("directoryLeftTree");
        auto* Query = View.findChild<QLineEdit*>("directoryQuery");
        auto* Filter = View.findChild<QComboBox*>("directoryStatusFilter");
        QVERIFY(Query->isEnabled()); QVERIFY(Filter->isEnabled());
        DirectoryProgress Batch; Batch.phase_ = "scan"; Batch.side_ = -2;
        for (const auto Name : {"src/a", "src/b", "src/c"}) {
            DirectoryRow Row; Row.path_ = Name; Row.statuses_[0] = 18; Row.sides_[0].present_ = true;
            Batch.rows_.append(Row);
        }
        View.ApplyProgress(Batch); Tree->expandAll();
        Tree->setCurrentIndex(Tree->model()->index(0, 0, Tree->model()->index(0, 0)));
        View.findChild<QPushButton*>("directoryPrioritize")->click();
        QCOMPARE(Input.directoryProgress_->Priority(), QString("src/a"));
        QVERIFY(!View.NavigateDifference(1));
        Query->setText("src/"); Filter->setCurrentIndex(1);
        QCOMPARE(Tree->model()->rowCount(), 0);
        Batch.phase_ = "compare"; Batch.side_ = -1;
        Batch.rows_[0].statuses_[0] = 1; Batch.rows_[1].statuses_[0] = 17; Batch.rows_[2].statuses_[0] = 2;
        View.ApplyProgress(Batch);
        QTRY_COMPARE(Tree->model()->rowCount(), 1);
        QCOMPARE(Tree->model()->rowCount(Tree->model()->index(0, 0)), 1);
        QVERIFY(View.NavigateDifference(1));
        QCOMPARE(Tree->currentIndex().data(DirectoryTreeModel::PathRole).toString(), QString("src/c"));
        bool Opened = false;
        View.open_ = [&](Request Next) { Opened = true; QVERIFY(Next.readOnlyInputs_); };
        View.OpenCurrent(); QVERIFY(Opened);
        Query->clear(); Filter->setCurrentIndex(0);
        QCOMPARE(Tree->currentIndex().data(DirectoryTreeModel::PathRole).toString(), QString("src/a"));
        View.EndProgress();
        QVERIFY(!View.findChild<QPushButton*>("directoryMergePlan")->isEnabled());
        QVERIFY(!View.findChild<QPushButton*>("directoryPrioritize")->isVisible());
        View.close();
    }
    void directoryStreamingInteractionLatency()
    {
        DirectoryView view; view.resize(1300, 700); Request request; view.BeginComparison(request); view.show();
        auto* tree = view.findChild<QTreeView*>("directoryLeftTree"); auto* source = static_cast<DirectoryTreeModel*>(view.findChild<QAbstractItemModel*>("directoryTreeModel"));
        QVector<qint64> cycles; QElapsedTimer total; total.start();
        for (int phase = 0; phase < 2; ++phase) for (int offset = 0; offset < 32768; offset += 512)
        {
            DirectoryProgress batch; batch.side_ = phase == 0 ? 0 : -1; batch.phase_ = phase == 0 ? "scan" : "compare";
            for (int i = offset; i < offset + 512; ++i)
            {
                DirectoryRow row; row.path_ = QString("src/file%1.cpp").arg(i, 6, 10, QChar('0')); row.statuses_[0] = phase == 0 ? 18 : 2;
                row.sides_[0].present_ = true; row.sides_[0].path_ = row.path_; row.sides_[0].size_ = 1024; batch.rows_.append(row);
            }
            QSignalSpy inserted(source, &QAbstractItemModel::rowsInserted), updated(source, &QAbstractItemModel::dataChanged);
            QElapsedTimer cycle; cycle.start(); view.ApplyProgress(batch);
            QVERIFY(inserted.size() <= 2); QVERIFY(updated.size() <= 2);
            const auto root = tree->model()->index(0, 0); tree->expand(root);
            tree->verticalScrollBar()->setValue(offset % 2 ? 0 : tree->verticalScrollBar()->maximum());
            QCoreApplication::processEvents(); cycles.append(cycle.elapsed());
        }
        std::sort(cycles.begin(), cycles.end());
        qInfo("Streaming 32768 expanded siblings: total %lld ms, cycle p95 %lld ms, max %lld ms", total.elapsed(), cycles[cycles.size() * 95 / 100], cycles.back());
        QCOMPARE(source->VisibleEntries(), 32768); QCOMPARE(tree->model()->rowCount(tree->model()->index(0, 0)), 32768);
        tree->setFocus(); QTest::keyClick(tree, Qt::Key_End); QVERIFY(tree->currentIndex().isValid());
        const QPersistentModelIndex selected(tree->currentIndex()); const auto selectedPath = selected.data(DirectoryTreeModel::PathRole).toString();
        QSignalSpy resets(source, &QAbstractItemModel::modelReset); Result completed; completed.entries_ = source->Entries(); completed.directoryComplete_ = true; completed.completion_ = "Complete";
        QElapsedTimer finish; finish.start(); view.SetComparison(request, completed); QCoreApplication::processEvents();
        qInfo("Streaming completion reusing 32768 entries: %lld ms", finish.elapsed()); QCOMPARE(resets.size(), 0); QVERIFY(selected.isValid()); QCOMPARE(tree->currentIndex(), QModelIndex(selected));
        auto* table = view.findChild<QTableView*>("directoryTable"); QCOMPARE(table->model()->rowCount(), 0);
        finish.restart();
        view.findChild<QComboBox*>("directoryViewMode")->setCurrentIndex(1); QCOMPARE(table->model()->rowCount(), 32768);
        qInfo("First list switch ms=%lld", finish.elapsed());
        QCOMPARE(table->currentIndex().data().toString(), QDir::toNativeSeparators(selectedPath)); view.findChild<QComboBox*>("directoryViewMode")->setCurrentIndex(0);
        QCOMPARE(tree->currentIndex().data(DirectoryTreeModel::PathRole).toString(), selectedPath);
        auto* Query = view.findChild<QLineEdit*>("directoryQuery");
        finish.restart(); QTest::keyClicks(Query, "file000001"); QTRY_COMPARE(source->VisibleEntries(), 1);
        qInfo("Live search including debounce ms=%lld", finish.elapsed());
        finish.restart();
        for (int Step = 0; Step < 100; ++Step) QVERIFY(view.NavigateDifference(1));
        qInfo("100 filtered next-difference commands ms=%lld", finish.elapsed());
        Query->clear(); QCOMPARE(source->VisibleEntries(), 32768);
        QCOMPARE(tree->currentIndex().data(DirectoryTreeModel::PathRole).toString(), selectedPath); view.close();
    }
    void directoryLargeWorkspaceAcceptance()
    {
        auto leftPath = qEnvironmentVariable("HC_COMPARE_LARGE_LEFT"), rightPath = qEnvironmentVariable("HC_COMPARE_LARGE_RIGHT");
        std::unique_ptr<QTemporaryDir> Generated;
        if (leftPath.isEmpty() && rightPath.isEmpty() && qEnvironmentVariableIsSet("HC_COMPARE_GENERATE_LARGE")) {
            Generated = std::make_unique<QTemporaryDir>(); QVERIFY(Generated->isValid());
            leftPath = Generated->filePath("left"); rightPath = Generated->filePath("right");
            for (const auto& Root : {leftPath, rightPath}) {
                for (int I = 0; I < 100; ++I) {
                    const auto Folder = Root + QString("/src%1/sub").arg(I);
                    QVERIFY(QDir().mkpath(Folder));
                    for (int J = 0; J < 1000; ++J)
                        write(Folder + QString("/item%1.txt").arg(J), Root == leftPath || J % 100 ? "abc" : "abd");
                }
            }
        }
        if (leftPath.isEmpty() || rightPath.isEmpty()) QSKIP("Set HC_COMPARE_LARGE_LEFT/RIGHT for the local large-directory acceptance test");
        Request r; r.mode_ = "directory"; r.file1_ = leftPath; r.file2_ = rightPath; r.timeoutMs_ = 0; r.directory_.level_ = qEnvironmentVariable("HC_COMPARE_LARGE_LEVEL", "bytes");
        std::uint64_t peakPrivate = 0; QTimer sampler;
        connect(&sampler, &QTimer::timeout, &sampler, [&] { PROCESS_MEMORY_COUNTERS_EX counters{}; counters.cb = sizeof(counters);
            if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters))) peakPrivate = std::max<std::uint64_t>(peakPrivate, counters.PrivateUsage); });
        sampler.start(100);
        QElapsedTimer elapsed; elapsed.start(); CompareWindow window(r); window.resize(1400, 850); window.show();
        auto* tree = window.findChild<QTreeView*>("directoryLeftTree");
        qint64 MaxGap = 0, LongestAt = 0;
        QVector<qint64> eventGaps; QElapsedTimer heartbeat; heartbeat.start(); QTimer interaction;
        bool navigationReady = false;
        int ticks = 0, scrollChanges = 0; connect(&interaction, &QTimer::timeout, &interaction, [&] {
            eventGaps.append(heartbeat.restart());
            if (eventGaps.back() > MaxGap) { MaxGap = eventGaps.back(); LongestAt = elapsed.elapsed(); }
            if (navigationReady && tree->isVisible() && ++ticks % 10 == 0)
            {
                // Exercise additional branches while comparison remains active.
                for (int row = 0; row < std::min(3, tree->model()->rowCount()); ++row)
                {
                    const auto root = tree->model()->index(row, 0); if (tree->model()->rowCount(root)) tree->expand(root);
                    for (int child = 0; child < std::min(3, tree->model()->rowCount(root)); ++child)
                    { const auto branch = tree->model()->index(child, 0, root); if (tree->model()->rowCount(branch)) tree->expand(branch); }
                }
                auto* bar = tree->verticalScrollBar(); const auto before = bar->value();
                bar->setValue(ticks % 20 == 0 ? 0 : bar->maximum()); scrollChanges += bar->value() != before;
            }
        }); interaction.start(20);
        QTest::qWait(100);
        QTRY_VERIFY_WITH_TIMEOUT(tree->isVisible() || window.ExitCode() == 2, 30000);
        QVERIFY2(tree->isVisible(), qPrintable(window.findChild<QLabel*>("compareStatus")->text()));
        QVERIFY(tree->isEnabled());
        auto* streamedModel = window.findChild<QAbstractItemModel*>("directoryTreeModel"); QSignalSpy resets(streamedModel, &QAbstractItemModel::modelReset);
        if (QDir(leftPath).exists("src/qtbase/src/corelib"))
        {
            auto* source = static_cast<DirectoryTreeModel*>(streamedModel);
            auto* proxy = static_cast<QSortFilterProxyModel*>(tree->model());
            for (const auto& path : {QString("src"), QString("src/qtbase"), QString("src/qtbase/src"), QString("src/qtbase/src/corelib")})
            {
                QTRY_VERIFY_WITH_TIMEOUT(source->ForPath(path).isValid(), 20000);
                const auto index = proxy->mapFromSource(source->ForPath(path)); QVERIFY(index.isValid());
                tree->scrollTo(index); tree->setCurrentIndex(index); tree->expand(index);
                QVERIFY(tree->isExpanded(index)); QVERIFY(action(window, "취소")->isEnabled());
                qInfo("Interactive Qt branch %s at %lld ms", qPrintable(path), elapsed.elapsed());
            }
            const QString filePath = "src/qtbase/src/corelib/CMakeLists.txt";
            QTRY_VERIFY_WITH_TIMEOUT(source->ForPath(filePath).isValid(), 20000);
            const auto fileIndex = proxy->mapFromSource(source->ForPath(filePath)); tree->setCurrentIndex(fileIndex);
            QCOMPARE(source->Entry(source->ForPath(filePath))["status"].toString(), QString("Pending"));
            const auto existing = QApplication::topLevelWidgets();
            QVERIFY(QMetaObject::invokeMethod(tree, "activated", Qt::DirectConnection, Q_ARG(QModelIndex, fileIndex)));
            CompareWindow* opened = nullptr;
            for (auto* widget : QApplication::topLevelWidgets()) if (!existing.contains(widget))
                if (auto* candidate = dynamic_cast<CompareWindow*>(widget)) { opened = candidate; break; }
            QVERIFY(opened);
            QTRY_VERIFY_WITH_TIMEOUT(opened->findChild<ScintillaEditBase*>("FILE 1"), 20000);
            QVERIFY(!contents(opened->findChild<ScintillaEditBase*>("FILE 1")).isEmpty());
            QVERIFY(!contents(opened->findChild<ScintillaEditBase*>("FILE 2")).isEmpty());
            QVERIFY(action(window, "취소")->isEnabled());
            qInfo("Pending Qt file opened in separate comparison at %lld ms", elapsed.elapsed());
            QVERIFY(opened->grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/large-priority-file.png"));
            opened->close();
        }
        navigationReady = true;
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, tree->visualRect(tree->model()->index(0, 0)).center());
        QVERIFY(tree->currentIndex().isValid());
        qInfo("First incremental directory display: %lld ms", elapsed.elapsed());
        QVERIFY(window.findChild<QLabel*>("compareStatus")->text().contains("중"));
        const auto first = tree->model()->index(0, 0); tree->setCurrentIndex(first); tree->expand(first);
        // Save the screenshot after measurement. Encoding a full-size PNG
        // synchronously here would count the test harness as a UI stall.
        const auto ProgressCapture = window.grab();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<QLabel*>("compareStatus")->text().startsWith("디렉터리 비교") || window.ExitCode() == 2, 1200000);
        auto* model = static_cast<DirectoryTreeModel*>(window.findChild<QAbstractItemModel*>("directoryTreeModel")); QVERIFY(model);
        QCOMPARE(resets.size(), 0); QVERIFY(model->VisibleEntries() > 100000); QVERIFY(window.findChild<QLabel*>("compareStatus")->text().contains("디렉터리 비교"));
        qInfo("Large directory GUI ready: %lld ms, %d entries, sampled peak private %llu bytes", elapsed.elapsed(), model->VisibleEntries(), peakPrivate);
        interaction.stop(); eventGaps.append(heartbeat.elapsed()); std::sort(eventGaps.begin(), eventGaps.end());
        if (eventGaps.back() > MaxGap) LongestAt = elapsed.elapsed();
        qInfo("Longest timer gap ended at %lld ms", LongestAt);
        QVERIFY(ProgressCapture.save(QCoreApplication::applicationDirPath() + "/../HyperCompare/large-directory-progress.png"));
        QVERIFY(scrollChanges >= 20); qInfo("Verified actual scroll position changes: %d", scrollChanges);
        QVERIFY(!eventGaps.isEmpty()); qInfo("During Qt comparison with repeated scrolling: event-loop gap p95 %lld ms, max %lld ms, %lld samples", eventGaps[eventGaps.size() * 95 / 100], eventGaps.back(), eventGaps.size());
        ProcessControllerMemory()->Check();
        auto* view = static_cast<DirectoryView*>(window.findChild<QWidget*>("directoryView"));
        view->NavigateDifference(1); QVERIFY(tree->currentIndex().isValid());
        const auto root = tree->model()->index(0, 0); tree->expand(root);
        QTest::qWait(100); QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/large-directory-acceptance.png"));
        window.close();
    }
    void directoryPendingBranchesAndImmediateOpen()
    {
        QTemporaryDir dir; Request request; request.file1_ = dir.filePath("left"); request.file2_ = dir.filePath("right");
        request.directoryProgress_ = std::make_shared<DirectoryProgressChannel>();
        for (const auto& root : {request.file1_, request.file2_}) { QVERIFY(QDir().mkpath(root + "/src/deep/child")); write(root + "/src/deep/child/file.txt", "actual"); }
        DirectoryView view; view.BeginComparison(request); view.resize(1000, 600); view.show();
        auto* tree = view.findChild<QTreeView*>("directoryLeftTree");
        auto* source = static_cast<DirectoryTreeModel*>(view.findChild<QAbstractItemModel*>("directoryTreeModel"));
        QAbstractItemModelTester tester(source, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QPersistentModelIndex parent;
        for (const auto& path : {QString("src"), QString("src/deep"), QString("src/deep/child")})
        {
            DirectoryProgress progress; progress.phase_ = "scan"; progress.side_ = -2;
            DirectoryRow row; row.path_ = path; row.statuses_[0] = 18; row.sides_[0].present_ = true; row.sides_[0].directory_ = true;
            progress.rows_.append(row); view.ApplyProgress(progress);
            const auto index = tree->model()->index(0, 0, parent); QVERIFY(index.isValid());
            QCOMPARE(tree->model()->rowCount(index), 0); QVERIFY(tree->model()->hasChildren(index));
            tree->expand(index); QCoreApplication::processEvents(); QVERIFY(tree->isExpanded(index));
            QCOMPARE(request.directoryProgress_->Priority(), path); parent = index;
        }
        DirectoryProgress progress; progress.phase_ = "scan"; progress.side_ = -2;
        DirectoryRow row; row.path_ = "src/deep/child/file.txt"; row.statuses_[0] = 18; row.sides_[0].present_ = true;
        progress.rows_.append(row); view.ApplyProgress(progress);
        const auto file = tree->model()->index(0, 0, parent); tree->setCurrentIndex(file); QVERIFY(file.isValid());
        Request opened; bool called = false; view.open_ = [&](Request Input) { opened = std::move(Input); called = true; };
        QVERIFY(view.findChild<QPushButton*>("directoryOpenFile")->isEnabled());
        QVERIFY(QMetaObject::invokeMethod(tree, "activated", Qt::DirectConnection, Q_ARG(QModelIndex, file))); QVERIFY(called);
        QCOMPARE(request.directoryProgress_->Priority(), row.path_);
        // Right has not been enumerated, but its real content must not become empty.
        const auto actual = Execute(opened, std::make_shared<std::atomic_bool>(false), false);
        QVERIFY2(actual.exitCode_ == 0, qPrintable(actual.error_)); QCOMPARE(actual.inputs_.size(), std::size_t(2)); QCOMPARE(actual.inputs_[1].utf8_, QByteArray("actual"));
        view.EndProgress(); QVERIFY(tree->isExpanded(parent)); view.close();
    }
    void directoryProgressKeepsSelectionAndUpdatesStatus()
    {
        DirectoryView view; Request request; request.file1_ = "D:/left"; request.file2_ = "D:/right";
        view.BeginComparison(request); view.show(); auto* tree = view.findChild<QTreeView*>("directoryLeftTree");
        auto* source = static_cast<DirectoryTreeModel*>(view.findChild<QAbstractItemModel*>("directoryTreeModel"));
        QAbstractItemModelTester tester(source, QAbstractItemModelTester::FailureReportingMode::QtTest);
        DirectoryProgress batch; batch.side_ = 0; batch.phase_ = "scan";
        batch.rows_.append(QJsonObject{{"path", "src/a.txt"}, {"status", "Pending"}, {"left", QJsonObject{{"present", true}, {"path", "src/a.txt"}}}});
        view.ApplyProgress(batch); const auto root = tree->model()->index(0, 0); tree->expand(root);
        const QPersistentModelIndex selected(tree->model()->index(0, 0, root)); tree->setCurrentIndex(selected);
        QVERIFY(view.findChild<QPushButton*>("directoryOpenFile")->isEnabled());
        batch.rows_ = {}; batch.rows_.append(QJsonObject{{"path", "src/b.txt"}, {"status", "Pending"}, {"left", QJsonObject{{"present", true}}}});
        view.ApplyProgress(batch); QVERIFY(selected.isValid()); QCOMPARE(tree->currentIndex(), QModelIndex(selected)); QVERIFY(tree->isExpanded(root));
        batch.side_ = -1; batch.phase_ = "compare"; batch.rows_ = {};
        batch.currentPath_ = "src/a.txt"; batch.comparedBytes_ = 512; batch.fileBytes_ = 1024;
        view.ApplyProgress(batch);
        const auto Labels = view.findChildren<QLabel*>();
        QVERIFY(std::any_of(Labels.begin(), Labels.end(), [](QLabel* Label) {
            return Label->text().contains("50%") && Label->text().contains("src/a.txt");
        }));
        batch.currentPath_.clear();
        batch.rows_.append(QJsonObject{{"path", "src/a.txt"}, {"status", "LeftOnly"}, {"left", QJsonObject{{"present", true}}}});
        view.ApplyProgress(batch); QVERIFY(view.findChild<QPushButton*>("directoryOpenFile")->isEnabled());
        QCOMPARE(tree->currentIndex().siblingAtColumn(1).data().toString(), QString("왼쪽만 존재"));
        Result final; final.entries_ = source->Entries(); view.SetComparison(request, final);
        QCOMPARE(tree->currentIndex().data(DirectoryTreeModel::PathRole).toString(), QString("src/a.txt"));
        QVERIFY(tree->isExpanded(tree->currentIndex().parent())); view.close();
    }
    void directoryTreeLargeModel()
    {
        QJsonArray rows;
        for (int i = 0; i < 100000; ++i) rows.append(QJsonObject{{"path", QString("src/file%1.cpp").arg(i, 6, 10, QChar('0'))}, {"status", i == 99999 ? "Conflict" : "Equal"}});
        DirectoryView view; view.resize(1200, 700); Result value; value.entries_ = rows;
        QElapsedTimer timer; timer.start(); view.SetComparison({}, value); const auto setupMs = timer.elapsed(); view.show(); const auto showMs = timer.elapsed();
        auto* left = view.findChild<QTreeView*>("directoryLeftTree"); auto* right = view.findChild<QTreeView*>("directoryRightTree");
        QCOMPARE(left->model()->rowCount(), 1); QCOMPARE(left->model()->rowCount(left->model()->index(0, 0)), 100000);
        auto* status = view.findChild<QComboBox*>("directoryStatusFilter"); status->setCurrentIndex(2); view.NavigateDifference(1);
        QCOMPARE(left->currentIndex().data().toString(), QString("file099999.cpp"));
        QCOMPARE(right->currentIndex().data(DirectoryTreeModel::PathRole), left->currentIndex().data(DirectoryTreeModel::PathRole));
        qInfo("100000-entry paired trees: setup %lld ms, show %lld ms, filter/navigation %lld ms", setupMs, showMs - setupMs, timer.elapsed() - showMs);
        view.findChild<QLineEdit*>("directoryQuery")->setText("absent"); QCOMPARE(left->model()->rowCount(), 0); view.NavigateDifference(-1);
        view.findChild<QLineEdit*>("directoryQuery")->clear(); view.NavigateDifference(1);
        view.SetComparison({}, {}); QCOMPARE(left->model()->rowCount(), 0); QVERIFY(!left->currentIndex().isValid());
        view.close();
    }
    void displayPathsKeepCanonicalData()
    {
        const auto Path = QString::fromUtf8("src/한글/file.txt");
        const auto Display = QDir::toNativeSeparators(Path);
        const QJsonObject Entry{{"path", Path}, {"status", "Different"}};
        DirectoryModel Flat; Flat.SetEntries(QJsonArray{Entry});
        QCOMPARE(Flat.index(0, 0).data().toString(), Display);
        QVERIFY(Flat.index(0, 0).data(Qt::ToolTipRole).toString().startsWith(Display + '\n'));
        QCOMPARE(Flat.index(0, 0).data(Qt::UserRole).toJsonObject()["path"].toString(), Path);
        DirectoryTreeModel Tree; Tree.SetEntries(QJsonArray{Entry});
        const auto Leaf = Tree.ForPath(Path); QVERIFY(Leaf.isValid());
        QCOMPARE(Leaf.data(DirectoryTreeModel::PathRole).toString(), Path);
        QVERIFY(Leaf.data(Qt::ToolTipRole).toString().startsWith(Display + '\n'));
        ArchiveModel Archive(QJsonArray{Entry}, nullptr);
        QCOMPARE(Archive.index(0, 0).data().toString(), Display);
        QCOMPARE(Archive.index(0, 0).data(Qt::ToolTipRole).toString(), Display);
        QCOMPARE(Archive.index(0, 0).data(Qt::UserRole).toJsonObject()["path"].toString(), Path);
        DirectoryPlanModel Plan(nullptr); Plan.SetPlan({{"actions", QJsonArray{Entry}}});
        QCOMPARE(Plan.index(0, 0).data().toString(), Display);
        QCOMPARE(Plan.Plan()["actions"].toArray()[0].toObject()["path"].toString(), Path);
    }
    void directoryVirtualModelAndNavigation()
    {
        DirectoryModel model; QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QJsonArray rows;
        for (int i = 0; i < 100000; ++i) rows.append(QJsonObject{{"path", QString("src/file%1.cpp").arg(i, 6, 10, QChar('0'))}, {"status", i == 99999 ? "Conflict" : "Equal"}});
        model.SetEntries(rows); QCOMPARE(model.rowCount(), 100000); QCOMPARE(model.columnCount(), 5);
        QCOMPARE(model.rowCount(model.index(0, 0)), 0); QVERIFY(!model.data({}).isValid());
        DirectoryView view; Request r; Result value; value.entries_ = rows; value.directoryLevel_ = "bytes"; view.SetComparison(r, value);
        view.findChild<QComboBox*>("directoryViewMode")->setCurrentIndex(1);
        auto* table = view.findChild<QTableView*>("directoryTable"); auto* filter = view.findChild<QComboBox*>("directoryStatusFilter");
        auto* query = view.findChild<QLineEdit*>("directoryQuery"); QCOMPARE(table->model()->rowCount(), 100000);
        filter->setCurrentIndex(2); QCOMPARE(table->model()->rowCount(), 1);
        view.NavigateDifference(1); QCOMPARE(table->currentIndex().data().toString(), QString("src\\file099999.cpp"));
        query->setText("does-not-exist"); QCOMPARE(table->model()->rowCount(), 0); view.NavigateDifference(-1);
        filter->setCurrentIndex(0); query->setText("FILE09999"); QCOMPARE(table->model()->rowCount(), 10);
        model.SetEntries({}); QCOMPARE(model.rowCount(), 0);
    }
    void directoryWindowFiltersAndFileRequest()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.base_ = dir.filePath("base"); r.theme_ = "light";
        for (const auto& root : {r.file1_, r.file2_, r.base_}) { QVERIFY(QDir().mkpath(root + "/src")); write(root + "/same.txt", "same"); }
        write(r.file1_ + "/src/changed.cpp", "left"); write(r.file2_ + "/src/changed.cpp", "right"); write(r.base_ + "/src/changed.cpp", "base");
        write(r.file1_ + "/only-left.txt", "new"); CompareWindow window(r); window.show(); window.activateWindow();
        auto* table = window.findChild<QTableView*>("directoryTable"); QTRY_COMPARE_WITH_TIMEOUT(table->model()->rowCount(), 4, 10000);
        QTRY_VERIFY(window.findChild<QLabel*>("compareStatus")->text().startsWith("디렉터리 비교"));
        window.findChild<QComboBox*>("directoryViewMode")->setCurrentIndex(1);
        QVERIFY(window.findChild<QLabel*>("compareStatus")->text().contains("충돌 1개"));
        QVERIFY(window.findChildren<ScintillaEditBase*>().isEmpty()); QVERIFY(!window.findChild<QTreeWidget*>("compareChanges")->isVisible());
        auto* filter = window.findChild<QComboBox*>("directoryStatusFilter"); auto* query = window.findChild<QLineEdit*>("directoryQuery");
        filter->setCurrentIndex(2); QCOMPARE(table->model()->rowCount(), 1); action(window, "다음 차이")->trigger();
        auto* open = window.findChild<QPushButton*>("directoryOpenFile"); QVERIFY(open->isEnabled());
        auto* view = static_cast<DirectoryView*>(window.findChild<QWidget*>("directoryView"));
        Request child; view->open_ = [&](Request Input) { child = std::move(Input); }; QTest::mouseClick(open, Qt::LeftButton);
        QCOMPARE(child.file1_, r.file1_ + "/src/changed.cpp"); QCOMPARE(child.base_, r.base_ + "/src/changed.cpp"); QCOMPARE(child.mode_, QString("compare"));
        filter->setCurrentIndex(0); query->setText("only-left"); table->setCurrentIndex(table->model()->index(0, 0)); QVERIFY(open->isEnabled());
        QTest::mouseClick(open, Qt::LeftButton); QVERIFY(child.allowMissingInputs_[1]);
        query->clear(); QTest::qWait(40); QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/directory-light.png"));
        action(window, "Dark")->setChecked(true); QTest::qWait(40); QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/directory-dark.png"));
        write(r.file1_ + "/new.txt", "new"); action(window, "다시 비교")->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(table->model()->rowCount(), 5, 10000); window.close();
    }
    void threeFilePairSelectionAndSnapshots()
    {
        Preferences{}.SetValue("view/alignSourceRows", true);
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("one.cpp"); r.file2_ = dir.filePath("two.cpp"); r.file3_ = dir.filePath("three.cpp"); r.theme_ = "light";
        const auto a = lines(0, 120), b = lines(0, 30) + QString::fromUtf8("value B 한글😀\r\n").toUtf8() + lines(31, 120);
        const auto c = QByteArray("prefix\r\nsecond\r\n") + lines(0, 30) + QString::fromUtf8("value C 한굴😃\r\n").toUtf8() + lines(31, 120) + "tail\r\n";
        write(r.file1_, a); write(r.file2_, b); write(r.file3_, c);
        CompareWindow window(r); window.show(); window.activateWindow();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("FILE 3"), 10000);
        auto* selector = window.findChild<QComboBox*>("comparePairSelector"); QTRY_VERIFY_WITH_TIMEOUT(selector->isVisible(), 10000); QCOMPARE(selector->count(), 3);
        const std::array<ScintillaEditBase*, 3> editors{window.findChild<ScintillaEditBase*>("FILE 1"), window.findChild<ScintillaEditBase*>("FILE 2"), window.findChild<ScintillaEditBase*>("FILE 3")};
        auto* bar = window.findChild<OverviewBar*>(); auto* tree = window.findChild<QTreeWidget*>("compareChanges");
        editors[0]->setFocus(); QTest::qWait(50);
        for (auto* editor : editors) editor->send(SCI_SETSEL, 2, 4);
        write(r.file1_, "external one"); write(r.file2_, "external two"); write(r.file3_, "external three");
        const std::array<std::array<int, 2>, 3> pairs{{{0, 1}, {0, 2}, {1, 2}}};
        for (const auto index : {1, 2, 0, 2, 1})
        {
            selector->setFocus(); selector->setCurrentIndex(index); QTest::qWait(20);
            const auto first = pairs[index][0], second = pairs[index][1], inactive = 3 - first - second;
            QCOMPARE(tree->headerItem()->text(1), editors[first]->objectName()); QCOMPARE(tree->headerItem()->text(2), editors[second]->objectName());
            QVERIFY(bar->accessibleName().contains(QString::number(second + 1)));
            for (auto* editor : editors)
            {
                QCOMPARE(editor->send(SCI_GETANCHOR), sptr_t(2)); QCOMPARE(editor->send(SCI_GETCURRENTPOS), sptr_t(4));
                QCOMPARE(editor->send(SCI_GETMODIFY), sptr_t(0)); QCOMPARE(editor->send(SCI_CANUNDO), sptr_t(0));
            }
            QCOMPARE(editors[inactive]->send(GetLeadingRows), sptr_t(0));
            for (sptr_t line = 0; line < editors[inactive]->send(SCI_GETLINECOUNT); ++line)
            {
                QVERIFY(!(editors[inactive]->send(SCI_MARKERGET, uptr_t(line)) & (1 << 8)));
                const auto position = editors[inactive]->send(SCI_POSITIONFROMLINE, uptr_t(line));
                QCOMPARE(editors[inactive]->send(SCI_INDICATORVALUEAT, sourceDifferenceIndicator, position), sptr_t(0));
            }
            const auto inactiveTop = editors[inactive]->send(SCI_GETFIRSTVISIBLELINE);
            editors[first]->send(SCI_SETFIRSTVISIBLELINE, 45);
            QTRY_COMPARE(editors[second]->send(SCI_GETFIRSTVISIBLELINE), sptr_t(45));
            QCOMPARE(editors[inactive]->send(SCI_GETFIRSTVISIBLELINE), inactiveTop);
            QCOMPARE(contents(editors[0]), a); QCOMPARE(contents(editors[1]), b); QCOMPARE(contents(editors[2]), c);
        }
        // Actual keyboard pair selection, then F7 navigation on the selected pair only.
        selector->setFocus(); QTest::keyClick(selector, Qt::Key_Down); QCOMPARE(selector->currentIndex(), 2);
        editors[0]->send(SCI_SETFIRSTVISIBLELINE, 65); const auto inactiveTop = editors[0]->send(SCI_GETFIRSTVISIBLELINE);
        action(window, "다음 차이")->trigger(); QCOMPARE(editors[0]->send(SCI_GETFIRSTVISIBLELINE), inactiveTop);
        QVERIFY(tree->currentItem());
        QCOMPARE(editors[1]->send(SCI_LINEFROMPOSITION, uptr_t(editors[1]->send(SCI_GETCURRENTPOS))), sptr_t(tree->currentItem()->data(1, Qt::UserRole).toULongLong()));
        QCOMPARE(editors[2]->send(SCI_LINEFROMPOSITION, uptr_t(editors[2]->send(SCI_GETCURRENTPOS))), sptr_t(tree->currentItem()->data(2, Qt::UserRole).toULongLong()));
        bar->setFocus(); QTest::keyClick(bar, Qt::Key_End); QCOMPARE(editors[0]->send(SCI_GETFIRSTVISIBLELINE), inactiveTop);
        action(window, "왼쪽·오른쪽 표시 줄 정렬")->setChecked(false); action(window, "왼쪽·오른쪽 스크롤 동기화")->setChecked(false);
        const auto thirdTop = editors[2]->send(SCI_GETFIRSTVISIBLELINE); editors[1]->send(SCI_SETFIRSTVISIBLELINE, 10);
        QCOMPARE(editors[2]->send(SCI_GETFIRSTVISIBLELINE), thirdTop);
        action(window, "왼쪽·오른쪽 스크롤 동기화")->setChecked(true);
        editors[1]->send(SCI_SETFIRSTVISIBLELINE, 25); QTRY_VERIFY(editors[2]->send(SCI_GETFIRSTVISIBLELINE) < 40);
        QTest::qWait(40); QVERIFY(window.grab().save(dir.filePath("three-pair-light.png")));
        action(window, "Dark")->setChecked(true); QTest::qWait(40);
        QVERIFY(window.grab().save(dir.filePath("three-pair-dark.png")));
        // Recompare adopts new disk snapshots and retains the selected pair.
        write(r.file1_, "same"); write(r.file2_, "different"); write(r.file3_, "same");
        QPointer<ScintillaEditBase> previous = editors[0]; action(window, "다시 비교")->trigger(); QVERIFY(!selector->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(!action(window, "취소")->isEnabled(), 10000); QVERIFY(!previous);
        QCOMPARE(selector->currentIndex(), 2); selector->setCurrentIndex(1);
        QCOMPARE(tree->topLevelItemCount(), 0); QCOMPARE(window.ExitCode(), 1);
        QCOMPARE(contents(window.findChild<ScintillaEditBase*>("FILE 3")), QByteArray("same"));
        window.close();
    }
    void threeFilePairFailureAndBaseIsolation()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("a"); r.file2_ = dir.filePath("b"); r.file3_ = dir.filePath("c");
        write(r.file1_, ""); write(r.file2_, "x"); write(r.file3_, ""); CompareWindow window(r); window.show();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("FILE 3"), 10000);
        auto* selector = window.findChild<QComboBox*>("comparePairSelector"); selector->setCurrentIndex(1);
        QCOMPARE(window.findChild<QTreeWidget*>("compareChanges")->topLevelItemCount(), 0);
        QVERIFY(QFile::remove(r.file3_)); action(window, "다시 비교")->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(!action(window, "취소")->isEnabled(), 10000);
        QVERIFY(selector->isHidden()); QVERIFY(window.findChildren<ScintillaEditBase*>().isEmpty());
        QVERIFY(window.findChild<OverviewBar*>()->isHidden());
        write(r.file3_, "z"); action(window, "다시 비교")->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("FILE 3"), 10000); QVERIFY(selector->isVisible()); window.close();
        r.base_ = r.file3_; r.file3_.clear(); r.mode_ = "merge"; r.output_ = dir.filePath("out");
        CompareWindow merge(r); merge.show(); QTRY_VERIFY_WITH_TIMEOUT(merge.findChild<ScintillaEditBase*>("RESULT"), 10000);
        QVERIFY(merge.findChild<QComboBox*>("comparePairSelector")->isHidden());
        action(merge, "왼쪽 전체 선택")->trigger(); action(merge, "결과 저장")->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(merge.ExitCode(), 0, 10000); merge.close();
    }
    void overviewMinimapGeometryAndInvalidation()
    {
        Preferences{}.SetValue("view/alignSourceRows", true);
        QTemporaryDir Dir; Request Input; Input.file1_ = Dir.filePath("first.cpp"); Input.file2_ = Dir.filePath("second.cpp"); Input.theme_ = "dark";
        QByteArray Source;
        for (int Line = 0; Line < 400; ++Line) Source += QByteArray(Line % 12, ' ') + "int value" + QByteArray::number(Line) + " = 123;\r\n";
        write(Input.file1_, Source); write(Input.file2_, Source);
        CompareWindow Window(Input); Window.show(); Window.activateWindow();
        QTRY_VERIFY_WITH_TIMEOUT(Window.findChild<ScintillaEditBase*>("FILE 1"), 10000);
        auto* Left = Window.findChild<ScintillaEditBase*>("FILE 1"); auto* Bar = Window.findChild<OverviewBar*>();
        QTRY_VERIFY(Window.findChild<QMessageBox*>());
        Window.findChild<QMessageBox*>()->accept(); QTRY_VERIFY(!Window.findChild<QMessageBox*>());
        Window.activateWindow(); Left->setFocus(); QTRY_VERIFY(Left->hasFocus());
        QTRY_VERIFY(Bar->isVisible()); QTest::qWait(60);
        QVERIFY(Bar->width() >= 72); QVERIFY(Bar->mapToGlobal(QPoint()).x() + Bar->width() <= Left->mapToGlobal(QPoint()).x());
        const auto Top = Bar->mapFromGlobal(Left->mapToGlobal(QPoint())).y();
        QVERIFY(Top > Bar->fontMetrics().height());
        const auto Dpr = Bar->devicePixelRatioF();
        qInfo("Minimap UI DPR: %.2f", Dpr);
        const QRect Interior(qRound(10 * Dpr), qRound(Top * Dpr), qRound(16 * Dpr), qRound((Bar->height() - Top - 5) * Dpr));
        const auto Before = Bar->grab().toImage().copy(Interior);
        const auto Track = CompareColor("barTrack", true); int Ink = 0;
        for (int Y = 0; Y < Before.height(); ++Y) for (int X = 0; X < Before.width(); ++X) Ink += Before.pixelColor(X, Y) != Track;
        QVERIFY(Ink > 30); // Identical documents still have a visible document silhouette.
        Bar->setFocus(); QTest::keyClick(Bar, Qt::Key_PageDown); QTest::qWait(30);
        QVERIFY(Left->send(SCI_GETFIRSTVISIBLELINE) > 0);
        QCOMPARE(Bar->grab().toImage().copy(Interior), Before); // Scrolling moves only the external viewport brackets.
        QVERIFY(Bar->accessibleDescription().contains(QString::number(Left->send(SCI_GETFIRSTVISIBLELINE) + 1)));
        QTest::keyClick(Bar, Qt::Key_Escape); QTRY_VERIFY(Left->hasFocus());
        Left->send(SCI_SETSEL, 0, Left->send(SCI_GETLENGTH));
        Left->send(SCI_REPLACESEL, 0, reinterpret_cast<sptr_t>("short\r\n"));
        QVERIFY(!Bar->isEnabled());
        QCOMPARE(Bar->grab().toImage().copy(Interior), Before);
        QTRY_COMPARE_WITH_TIMEOUT(Window.findChild<QTreeWidget*>("compareChanges")->topLevelItemCount(), 1, 10000);
        QTRY_VERIFY(Bar->isEnabled());
        Bar->setFocus(); QTest::keyClick(Bar, Qt::Key_Home);
        QVERIFY(Bar->grab().toImage().copy(Interior) != Before);
        QCOMPARE(contents(Left), QByteArray("short\r\n")); QVERIFY(Left->send(SCI_CANUNDO));
        Left->send(SCI_SETSAVEPOINT); Left->setFocus(); QTest::qWait(30); Window.close();
    }
    void overviewNavigationAndAppearance()
    {
        Preferences{}.SetValue("view/alignSourceRows", true);
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left.cpp"); r.file2_ = dir.filePath("right.cpp"); r.theme_ = "light";
        const auto a = lines(0, 1000);
        const auto b = QByteArray("inserted\r\n") + lines(0, 180) + lines(180, 240, "changed") + lines(240, 600) + lines(640, 1000) + "tail\r\n";
        write(r.file1_, a); write(r.file2_, b);
        CompareWindow window(r); window.show(); window.activateWindow();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("FILE 1"), 10000);
        auto* left = window.findChild<ScintillaEditBase*>("FILE 1"); auto* right = window.findChild<ScintillaEditBase*>("FILE 2");
        auto* bar = window.findChild<OverviewBar*>(); QVERIFY(bar); QTRY_VERIFY(bar->isVisible());
        QVERIFY(!bar->accessibleName().isEmpty()); QVERIFY(bar->width() >= 48);
        left->setFocus(); QTest::qWait(50);
        left->send(SCI_SETSEL, 2, 8); right->send(SCI_SETSEL, 3, 9);
        QTest::qWait(30); const auto initial = bar->grab().toImage();
        // A one-bin insertion at BOF remains visible under the viewport marker.
        const auto scale = initial.devicePixelRatio();
        const auto top = bar->mapFromGlobal(left->mapToGlobal(QPoint())).y();
        const auto lane = (bar->width() - 20) / 2;
        QCOMPARE(initial.pixelColor(qRound((6 + lane + 8 + lane - 2) * scale), qCeil(top * scale)), fm::style::themeColorsFor(bar)[fm::style::Token::Ok]);
        QCOMPARE(left->send(SCI_GETANCHOR), sptr_t(2));
        QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier, QPoint(bar->width() / 4, bar->height() / 2));
        QTRY_VERIFY(left->send(SCI_GETFIRSTVISIBLELINE) > 400 && left->send(SCI_GETFIRSTVISIBLELINE) < 600);
        QTRY_COMPARE(right->send(SCI_GETFIRSTVISIBLELINE), left->send(SCI_GETFIRSTVISIBLELINE));
        QVERIFY(bar->hasFocus()); QVERIFY(initial != bar->grab().toImage());
        QCOMPARE(left->send(SCI_GETANCHOR), sptr_t(2));
        const auto before = left->send(SCI_GETFIRSTVISIBLELINE);
        QTest::keyClick(bar, Qt::Key_PageDown); QVERIFY(left->send(SCI_GETFIRSTVISIBLELINE) > before);
        const auto advanced = left->send(SCI_GETFIRSTVISIBLELINE);
        QTest::keyClick(bar, Qt::Key_Up); QCOMPARE(left->send(SCI_GETFIRSTVISIBLELINE), advanced - 1);
        QTest::keyClick(bar, Qt::Key_Down); QCOMPARE(left->send(SCI_GETFIRSTVISIBLELINE), advanced);
        QTest::keyClick(bar, Qt::Key_PageUp); QCOMPARE(left->send(SCI_GETFIRSTVISIBLELINE), before);
        QTest::keyClick(bar, Qt::Key_Home); QTRY_COMPARE(left->send(SCI_GETFIRSTVISIBLELINE), sptr_t(0));
        const auto map = AlignmentMap::Build(SplitLines(a.toStdString()).size(), SplitLines(b.toStdString()).size(), Diff(a.toStdString(), b.toStdString()));
        QTest::keyClick(bar, Qt::Key_End); QTRY_COMPARE(left->send(SCI_GETFIRSTVISIBLELINE), sptr_t(map.RowCount()));
        QTest::mousePress(bar, Qt::LeftButton, Qt::NoModifier, QPoint(bar->width() / 4, bar->height() * 3 / 4));
        const QPoint drag(bar->width() / 4, bar->height() / 4);
        QMouseEvent move(QEvent::MouseMove, QPointF(drag), QPointF(bar->mapToGlobal(drag)), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(bar, &move); QTest::mouseRelease(bar, Qt::LeftButton, Qt::NoModifier, drag);
        QTRY_VERIFY(left->send(SCI_GETFIRSTVISIBLELINE) < 300);
        action(window, "왼쪽·오른쪽 표시 줄 정렬")->setChecked(false);
        action(window, "왼쪽·오른쪽 스크롤 동기화")->setChecked(false);
        QTest::keyClick(bar, Qt::Key_Right); QTest::keyClick(bar, Qt::Key_Home);
        const auto leftTop = left->send(SCI_GETFIRSTVISIBLELINE);
        QCOMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(0)); QVERIFY(leftTop > 0);
        QTest::keyClick(bar, Qt::Key_End); QCOMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(map.LineCount(1)));
        QCOMPARE(left->send(SCI_GETFIRSTVISIBLELINE), leftTop);
        QTest::keyClick(bar, Qt::Key_Left); QTest::keyClick(bar, Qt::Key_Home);
        QCOMPARE(left->send(SCI_GETFIRSTVISIBLELINE), sptr_t(0));
        QCOMPARE(left->send(SCI_GETANCHOR), sptr_t(2));
        auto* toggle = action(window, "차이 개요 막대"); toggle->setChecked(false); QVERIFY(bar->isHidden());
        toggle->setChecked(true); QTRY_VERIFY(bar->isVisible());
        QCOMPARE(left->send(SCI_GETANCHOR), sptr_t(2)); QCOMPARE(left->send(SCI_GETCURRENTPOS), sptr_t(8));
        QCOMPARE(right->send(SCI_GETANCHOR), sptr_t(3)); QCOMPARE(right->send(SCI_GETCURRENTPOS), sptr_t(9));
        for (auto* editor : {left, right}) { QCOMPARE(editor->send(SCI_GETMODIFY), sptr_t(0)); QCOMPARE(editor->send(SCI_CANUNDO), sptr_t(0)); }
        QCOMPARE(contents(left), a); QCOMPARE(contents(right), b);
        left->send(SCI_SETFIRSTVISIBLELINE, 170); right->send(SCI_SETFIRSTVISIBLELINE, 171);
        const auto Evidence = qEnvironmentVariable("HC_MINIMAP_EVIDENCE_DIR", dir.path()); QDir{}.mkpath(Evidence);
        const auto DprSuffix = QString::number(bar->devicePixelRatioF());
        QTest::qWait(40); QVERIFY(window.grab().save(Evidence + "/overview-light-" + DprSuffix + ".png"));
        action(window, "Dark")->setChecked(true); QTest::qWait(40);
        QVERIFY(window.grab().save(Evidence + "/overview-dark-" + DprSuffix + ".png")); window.close();
    }
    void overviewRecompareAndMergePreservation()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left.cpp");
        r.file2_ = dir.filePath("right.cpp"); r.base_ = dir.filePath("base.cpp"); r.output_ = dir.filePath("out.cpp");
        const auto a = lines(0, 500), b = lines(0, 200) + QByteArray("right\r\n") + lines(201, 500);
        write(r.file1_, a); write(r.file2_, b); write(r.base_, lines(0, 200) + QByteArray("base\r\n") + lines(201, 500));
        CompareWindow window(r); window.show();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("RESULT"), 10000);
        auto* output = window.findChild<ScintillaEditBase*>("RESULT"); auto* base = window.findChild<ScintillaEditBase*>("BASE");
        auto* left = window.findChild<ScintillaEditBase*>("LEFT"); auto* bar = window.findChild<OverviewBar*>();
        action(window, "왼쪽 전체 선택")->trigger(); output->send(SCI_INSERTTEXT, 0, reinterpret_cast<sptr_t>("manual\n"));
        const auto text = contents(output); const auto undo = output->send(SCI_GETUNDOCURRENT);
        auto* tree = window.findChild<QTreeWidget*>("compareChanges"); QVERIFY(tree->topLevelItem(0));
        const auto decision = tree->topLevelItem(0)->text(3);
        output->send(SCI_SETFIRSTVISIBLELINE, 20); base->send(SCI_SETFIRSTVISIBLELINE, 15);
        bar->setFocus(); QTest::keyClick(bar, Qt::Key_End);
        QCOMPARE(output->send(SCI_GETFIRSTVISIBLELINE), sptr_t(20)); QCOMPARE(base->send(SCI_GETFIRSTVISIBLELINE), sptr_t(15));
        QCOMPARE(tree->topLevelItem(0)->text(3), decision); QCOMPARE(contents(output), text); QCOMPARE(output->send(SCI_GETUNDOCURRENT), undo);
        write(r.file1_, "short left"); write(r.file2_, "short right"); action(window, "다시 비교")->trigger();
        QVERIFY(!bar->isEnabled()); QTRY_VERIFY_WITH_TIMEOUT(!action(window, "취소")->isEnabled(), 10000);
        QVERIFY(bar->isEnabled()); QTest::keyClick(bar, Qt::Key_End);
        QVERIFY(left->send(SCI_GETFIRSTVISIBLELINE) <= 1); QCOMPARE(contents(output), text); QCOMPARE(output->send(SCI_GETUNDOCURRENT), undo);
        QVERIFY(QFile::remove(r.file1_)); action(window, "다시 비교")->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(!action(window, "취소")->isEnabled(), 10000);
        QVERIFY(bar->isEnabled()); QTest::keyClick(bar, Qt::Key_Home); QCOMPARE(left->send(SCI_GETFIRSTVISIBLELINE), sptr_t(0));
        QCOMPARE(contents(output), text); QCOMPARE(output->send(SCI_GETUNDOCURRENT), undo);
        write(r.file1_, "short left"); action(window, "다시 비교")->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(!action(window, "취소")->isEnabled(), 10000);
        action(window, "전체 수동 완료")->trigger(); action(window, "결과 저장")->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(window.ExitCode(), 0, 10000);
        QFile saved(r.output_); QVERIFY(saved.open(QIODevice::ReadOnly)); QCOMPARE(saved.readAll(), text); window.close();
    }
    void overviewEmptyDisabledAndLifetime()
    {
        CompareWindow empty(Request{}); empty.show(); auto* emptyBar = empty.findChild<OverviewBar*>();
        QVERIFY(emptyBar->isHidden()); QVERIFY(!action(empty, "차이 개요 막대")->isEnabled()); empty.close();
        QTemporaryDir dir; QDir{}.mkpath(dir.filePath("one")); QDir{}.mkpath(dir.filePath("two"));
        Request r; r.file1_ = dir.filePath("one"); r.file2_ = dir.filePath("two"); r.mode_ = "directory";
        CompareWindow directory(r); directory.show();
        QTRY_VERIFY_WITH_TIMEOUT(directory.findChild<QWidget*>("directoryView")->isVisible(), 10000);
        QVERIFY(directory.findChild<OverviewBar*>()->isHidden()); QVERIFY(!action(directory, "차이 개요 막대")->isEnabled()); directory.close();
        auto* left = new ScintillaEditBase; auto* right = new ScintillaEditBase;
        setText(*left, ""); setText(*right, "abc"); left->send(SCI_SETENDATLASTLINE, 0); right->send(SCI_SETENDATLASTLINE, 0);
        auto map = std::make_shared<AlignmentMap>(AlignmentMap::Build(0, 1, {{0, 0, 0, 1, {}}}));
        OverviewBar bar(nullptr); bar.resize(60, 200); bar.SetSession(left, right, map); bar.show();
        QTest::keyClick(&bar, Qt::Key_End); QCOMPARE(left->send(SCI_GETFIRSTVISIBLELINE), sptr_t(0));
        QTest::keyClick(&bar, Qt::Key_Right); bar.setEnabled(false); const auto before = right->send(SCI_GETFIRSTVISIBLELINE);
        QKeyEvent attempt(QEvent::KeyPress, Qt::Key_End, Qt::NoModifier); QApplication::sendEvent(&bar, &attempt);
        QCOMPARE(right->send(SCI_GETFIRSTVISIBLELINE), before);
        bar.setEnabled(true); delete left; QVERIFY(bar.isHidden());
        bar.SetSession(nullptr, nullptr, {}); delete right; bar.resize(48, 16); bar.show();
        QApplication::sendEvent(&bar, &attempt); QVERIFY(!bar.grab().isNull()); bar.close();
    }
    void inlineHighlightsThemeSearchAndToggle()
    {
        Preferences{}.SetValue("view/alignSourceRows", true);
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left.cpp"); r.file2_ = dir.filePath("right.cpp"); r.theme_ = "light";
        const QByteArray a = QString::fromUtf8("int count = 10;\r\n// 한글😀 keep\r\nreturn count;\r\n").toUtf8();
        const QByteArray b = QString::fromUtf8("int count = 20;\r\n// 한굴😃 keep\r\nreturn count;\r\n").toUtf8();
        write(r.file1_, a); write(r.file2_, b);
        CompareWindow window(r); window.show(); window.activateWindow();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("FILE 1"), 10000);
        auto* left = window.findChild<ScintillaEditBase*>("FILE 1"); auto* right = window.findChild<ScintillaEditBase*>("FILE 2");
        const auto marked = [](ScintillaEditBase* Editor, int Position) { return Editor->send(SCI_INDICATORVALUEAT, sourceDifferenceIndicator, Position); };
        for (auto* editor : {left, right})
        {
            QCOMPARE(marked(editor, 12), sptr_t(1)); QCOMPARE(marked(editor, 13), sptr_t(0));
            for (int i = 23; i < 30; ++i) QCOMPARE(marked(editor, i), sptr_t(1));
            QCOMPARE(marked(editor, 22), sptr_t(0)); QCOMPARE(marked(editor, 30), sptr_t(0));
            QCOMPARE(editor->send(SCI_GETMODIFY), sptr_t(0)); QCOMPARE(editor->send(SCI_CANUNDO), sptr_t(0));
            QVERIFY(editor->send(SCI_MARKERGET, 0) & (1 << 8));
            editor->send(SCI_SETINDICATORCURRENT, 7); editor->send(SCI_SETINDICATORVALUE, 9);
        }
        auto* toggle = action(window, "줄 내부 차이 강조"); QVERIFY(toggle);
        toggle->setChecked(false); QCOMPARE(marked(left, 12), sptr_t(0));
        toggle->setChecked(true); QCOMPARE(marked(left, 12), sptr_t(1));
        QCOMPARE(left->send(SCI_GETINDICATORCURRENT), sptr_t(7)); QCOMPARE(left->send(SCI_GETINDICATORVALUE), sptr_t(9));
        left->setFocus(); left->send(SCI_SETSEL, 0, 0); action(window, "찾기")->trigger();
        auto* bar = window.findChild<FindBar*>(); auto* query = bar->findChild<QLineEdit*>("compareFindText");
        query->setText("10"); bar->Find(false); QTRY_COMPARE(left->send(SCI_GETSELECTIONSTART), sptr_t(12));
        QCOMPARE(left->send(SCI_GETSELECTIONEND), sptr_t(14)); QCOMPARE(marked(left, 12), sptr_t(1));
        QTest::qWait(60); QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/inline-light.png"));
        action(window, "Dark")->setChecked(true); QTest::qWait(60);
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/inline-dark.png"));
        QCOMPARE(marked(left, 12), sptr_t(1)); QCOMPARE(left->send(SCI_GETSELECTIONSTART), sptr_t(12));
        QCOMPARE(contents(left), a); QCOMPARE(contents(right), b);
        QCOMPARE(left->send(SCI_GETMODIFY), sptr_t(0)); QCOMPARE(left->send(SCI_CANUNDO), sptr_t(0));
        QCOMPARE(window.ExitCode(), 1); window.close();
    }
    void inlineWordAnchorsPresentationOnly()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left.txt"); r.file2_ = dir.filePath("right.txt");
        write(r.file1_, "alpha beta\n"); write(r.file2_, "beta alpha\n");
        CompareWindow window(r); window.show();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("FILE 1"), 10000);
        auto* left = window.findChild<ScintillaEditBase*>("FILE 1"); auto* right = window.findChild<ScintillaEditBase*>("FILE 2");
        for (int i = 0; i < 10; ++i)
        {
            QCOMPARE(left->send(SCI_INDICATORVALUEAT, sourceDifferenceIndicator, i), sptr_t(i < 6));
            QCOMPARE(right->send(SCI_INDICATORVALUEAT, sourceDifferenceIndicator, i), sptr_t(i >= 4));
        }
        QCOMPARE(contents(left), QByteArray("alpha beta\n")); QCOMPARE(contents(right), QByteArray("beta alpha\n"));
        QCOMPARE(left->send(SCI_CANUNDO), sptr_t(0)); QCOMPARE(right->send(SCI_CANUNDO), sptr_t(0));
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/word-highlights.png"));
        window.close();
    }
    void inlineGraphemeIndicatorsAndSourcePreservation()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left.txt"); r.file2_ = dir.filePath("right.txt");
        const QByteArray a = QString::fromUtf8("x e\u0301 👩‍💻 👍🏻 🇰🇷 z\n").toUtf8();
        const QByteArray b = QString::fromUtf8("x e\u0300 👨‍💻 👍🏿 🇯🇵 z\n").toUtf8();
        write(r.file1_, a); write(r.file2_, b); CompareWindow window(r); window.show();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("FILE 1"), 10000);
        auto* left = window.findChild<ScintillaEditBase*>("FILE 1"); auto* right = window.findChild<ScintillaEditBase*>("FILE 2");
        for (auto* editor : {left, right})
        {
            const auto text = contents(editor); int begin = 2;
            for (int token = 0; token < 4; ++token)
            {
                const int end = text.indexOf(' ', begin); QVERIFY(end > begin);
                for (int at = begin; at < end; ++at) QCOMPARE(editor->send(SCI_INDICATORVALUEAT, sourceDifferenceIndicator, at), sptr_t(1));
                QCOMPARE(editor->send(SCI_INDICATORVALUEAT, sourceDifferenceIndicator, end), sptr_t(0)); begin = end + 1;
            }
            QCOMPARE(editor->send(SCI_GETMODIFY), sptr_t(0)); QCOMPARE(editor->send(SCI_CANUNDO), sptr_t(0));
        }
        QCOMPARE(contents(left), a); QCOMPARE(contents(right), b);
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/grapheme-highlights.png")); window.close();
    }
    void inlineRecompareFallbackAndMergePreservation()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left.cpp");
        r.file2_ = dir.filePath("right.cpp"); r.base_ = dir.filePath("base.cpp"); r.output_ = dir.filePath("out.cpp");
        write(r.file1_, "head\naXb\nend"); write(r.file2_, "head\naYb\nend"); write(r.base_, "head\naZb\nend");
        CompareWindow window(r); window.show();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("RESULT"), 10000);
        auto* left = window.findChild<ScintillaEditBase*>("LEFT"); auto* output = window.findChild<ScintillaEditBase*>("RESULT");
        auto* base = window.findChild<ScintillaEditBase*>("BASE"); auto* status = window.findChild<QLabel*>("compareInlineStatus");
        QCOMPARE(left->send(SCI_INDICATORVALUEAT, sourceDifferenceIndicator, 6), sptr_t(1));
        QCOMPARE(base->send(SCI_INDICATORVALUEAT, sourceDifferenceIndicator, 6), sptr_t(0));
        QVERIFY(status->isHidden()); action(window, "왼쪽 전체 선택")->trigger();
        output->send(SCI_INSERTTEXT, 0, reinterpret_cast<sptr_t>("manual\n"));
        const auto before = contents(output); const auto undo = output->send(SCI_GETUNDOCURRENT);
        action(window, "줄 내부 차이 강조")->setChecked(false); action(window, "줄 내부 차이 강조")->setChecked(true);
        QCOMPARE(contents(output), before); QCOMPARE(output->send(SCI_GETUNDOCURRENT), undo);
        for (sptr_t i = 0; i < before.size(); ++i) QCOMPARE(output->send(SCI_INDICATORVALUEAT, sourceDifferenceIndicator, i), sptr_t(0));
        write(r.file1_, "prefix\nhead\naQb\nend"); action(window, "다시 비교")->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(!action(window, "취소")->isEnabled(), 10000);
        QCOMPARE(left->send(SCI_INDICATORVALUEAT, sourceDifferenceIndicator, 6), sptr_t(0));
        QCOMPARE(left->send(SCI_INDICATORVALUEAT, sourceDifferenceIndicator, 13), sptr_t(1));
        QCOMPARE(contents(output), before); QCOMPARE(output->send(SCI_GETUNDOCURRENT), undo);
        write(r.file1_, QByteArray(20000, 'a')); write(r.file2_, QByteArray(20000, 'b'));
        action(window, "다시 비교")->trigger(); QTRY_VERIFY_WITH_TIMEOUT(!action(window, "취소")->isEnabled(), 10000);
        QVERIFY(!status->isHidden()); QVERIFY(status->text().contains("1줄"));
        QCOMPARE(left->send(SCI_INDICATORVALUEAT, sourceDifferenceIndicator, 13), sptr_t(0));
        QVERIFY(left->send(SCI_MARKERGET, 0) & (1 << 8)); QCOMPARE(contents(output), before);
        write(r.file1_, QByteArray(20000, 'b')); action(window, "다시 비교")->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(!action(window, "취소")->isEnabled(), 10000);
        QVERIFY(status->isHidden()); QCOMPARE(contents(output), before); QCOMPARE(output->send(SCI_GETUNDOCURRENT), undo);
        action(window, "전체 수동 완료")->trigger(); action(window, "결과 저장")->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(window.ExitCode(), 0, 10000);
        QFile saved(r.output_); QVERIFY(saved.open(QIODevice::ReadOnly)); QCOMPARE(saved.readAll(), before); window.close();
    }
    void reintegrateResultPreservesManualUndoAndConflict()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.base_ = dir.filePath("base"); r.output_ = dir.filePath("out");
        for (const auto& path : {r.file1_, r.file2_, r.base_}) write(path, "a\nkeep\nz\n");
        CompareWindow window(r); window.show(); QTRY_VERIFY(window.findChild<ScintillaEditBase*>("RESULT"));
        auto* output = window.findChild<ScintillaEditBase*>("RESULT");
        output->send(SCI_SETTARGETRANGE, 0, 1); output->send(SCI_REPLACETARGET, 6, reinterpret_cast<sptr_t>("manual"));
        const auto manual = contents(output); QCOMPARE(manual, QByteArray("manual\nkeep\nz\n"));
        write(r.file1_, "a\nkeep\nnew\n"); write(r.file2_, "a\nkeep\nnew\n");
        action(window, "다시 비교")->trigger(); QTRY_VERIFY(!action(window, "취소")->isEnabled()); QCOMPARE(contents(output), manual);
        auto* reintegrate = window.findChild<QAction*>("reintegrateResult"); QVERIFY(reintegrate); QVERIFY(reintegrate->isEnabled()); reintegrate->trigger();
        QTRY_VERIFY(!action(window, "취소")->isEnabled()); const QByteArray expected = "manual\nkeep\nnew\n"; QCOMPARE(contents(output), expected);
        QVERIFY(!action(window, "결과 저장")->isEnabled()); QVERIFY(!QFileInfo::exists(r.output_));
        output->send(SCI_UNDO); QCOMPARE(contents(output), manual); output->send(SCI_REDO); QCOMPARE(contents(output), expected);
        const auto undo = output->send(SCI_GETUNDOCURRENT);
        write(r.file1_, "changed\nkeep\nnew\n"); write(r.file2_, "changed\nkeep\nnew\n"); reintegrate->trigger();
        QTRY_VERIFY(!action(window, "취소")->isEnabled()); QCOMPARE(contents(output), expected); QCOMPARE(output->send(SCI_GETUNDOCURRENT), undo);
        QVERIFY(window.findChild<QLabel*>("compareStatus")->text().contains("겹칩니다")); QVERIFY(!QFileInfo::exists(r.output_));
    }
    void changedInputWorkRecoveryRequiresReview()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.output_ = dir.filePath("out");
        write(r.file1_, "left\n"); write(r.file2_, "right\n"); const auto old = Execute(r, std::make_shared<std::atomic_bool>(false), false);
        MergeWork work{QByteArray("manual result\r\n"), std::vector<BlockState>(old.plan_->blocks_.size(), {0, 0, Resolution::Manual, false}), false};
        const auto path = dir.filePath("work.hcmerge"); const auto checkpoint = EncodeMergeWork(r, old, work, {}); write(path, checkpoint);
        write(r.file1_, "new left\n"); write(r.file2_, "new right\n");
        CompareWindow window(r); window.show(); QTRY_VERIFY(window.findChild<ScintillaEditBase*>("RESULT"));
        auto* output = window.findChild<ScintillaEditBase*>("RESULT"); const auto initial = contents(output);
        auto* recover = window.findChild<QAction*>("recoverMergeWork"); QVERIFY(recover); QVERIFY(recover->isEnabled());
        window.LoadWork(path); QTRY_VERIFY(!action(window, "취소")->isEnabled()); QCOMPARE(contents(output), initial);
        window.RecoverWork(path); QTRY_COMPARE(contents(output), work.text_);
        QVERIFY(!action(window, "결과 저장")->isEnabled()); QVERIFY(!QFileInfo::exists(r.output_)); QCOMPARE(readBytes(path), checkpoint);
        output->send(SCI_UNDO); QCOMPARE(contents(output), initial); output->send(SCI_REDO); QCOMPARE(contents(output), work.text_);
        QVERIFY(!action(window, "결과 저장")->isEnabled());
        action(window, "전체 수동 완료")->trigger(); action(window, "결과 저장")->trigger(); QTRY_COMPARE(window.ExitCode(), 0);
        QCOMPARE(readBytes(r.output_), work.text_); QCOMPARE(readBytes(path), checkpoint); window.close();
    }
    void legacyWorkRestoresTextWithReviewAndUndo()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left.txt"); r.file2_ = dir.filePath("right.txt"); r.output_ = dir.filePath("out.txt"); r.semantic_ = "off";
        write(r.file1_, "left\n"); write(r.file2_, "right\n"); const auto session = Execute(r, std::make_shared<std::atomic_bool>(false), false);
        MergeWork work{QByteArray("legacy manual result\n"), std::vector<BlockState>(session.plan_->blocks_.size(), {0, 0, Resolution::Manual, false}), false};
        auto object = QJsonDocument::fromJson(EncodeMergeWork(r, session, work, {})).object(); auto identity = object["identity"].toObject();
        identity.remove("generation"); identity["engineVersion"] = "myers-bounded-2";
        identity["generation"] = QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex());
        object["identity"] = identity; const auto path = dir.filePath("legacy.hcmerge"); write(path, QJsonDocument(object).toJson());
        CompareWindow window(r); window.show(); QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("RESULT"), 10000);
        auto* output = window.findChild<ScintillaEditBase*>("RESULT"); const auto initial = contents(output); window.LoadWork(path);
        QTRY_COMPARE_WITH_TIMEOUT(contents(output), work.text_, 10000); QVERIFY(!action(window, "결과 저장")->isEnabled());
        output->send(SCI_UNDO); QCOMPARE(contents(output), initial); output->send(SCI_REDO); QCOMPARE(contents(output), work.text_);
        action(window, "전체 수동 완료")->trigger(); QVERIFY(action(window, "결과 저장")->isEnabled());
        action(window, "결과 저장")->trigger(); QTRY_COMPARE_WITH_TIMEOUT(window.ExitCode(), 0, 10000); window.close();
    }
    void decisionPlanImportExportAndUndo()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.output_ = dir.filePath("out"); r.semantic_ = "off";
        write(r.file1_, "left\n"); write(r.file2_, "right\n"); CompareWindow window(r); window.show();
        auto* importAction = window.findChild<QAction*>("importDecisionPlan"); auto* exportAction = window.findChild<QAction*>("exportDecisionPlan"); QVERIFY(importAction); QVERIFY(exportAction);
        QTRY_VERIFY_WITH_TIMEOUT(importAction->isEnabled(), 10000); auto* output = window.findChild<ScintillaEditBase*>("RESULT"); QVERIFY(output);
        action(window, "오른쪽 전체 선택")->trigger(); const auto undo = output->send(SCI_GETUNDOCURRENT);
        const auto path = dir.filePath("plan.json"); window.ExportDecisions(path); QTRY_VERIFY_WITH_TIMEOUT(exportAction->isEnabled(), 10000);
        QVERIFY(QFileInfo::exists(path)); QCOMPARE(contents(output), QByteArray("right\n")); QCOMPARE(output->send(SCI_GETUNDOCURRENT), undo); QVERIFY(!QFileInfo::exists(r.output_));
        action(window, "왼쪽 전체 선택")->trigger(); QCOMPARE(contents(output), QByteArray("left\n"));
        window.ImportDecisions(path); QTRY_VERIFY_WITH_TIMEOUT(importAction->isEnabled(), 10000); QCOMPARE(contents(output), QByteArray("right\n")); QVERIFY(!QFileInfo::exists(r.output_));
        action(window, "실행 취소")->trigger(); QCOMPARE(contents(output), QByteArray("left\n"));
        action(window, "다시 실행")->trigger(); QCOMPARE(contents(output), QByteArray("right\n"));
        write(path, "invalid JSON"); const auto beforeFailure = output->send(SCI_GETUNDOCURRENT);
        window.ImportDecisions(path); QTRY_VERIFY_WITH_TIMEOUT(importAction->isEnabled(), 10000);
        QCOMPARE(contents(output), QByteArray("right\n")); QCOMPARE(output->send(SCI_GETUNDOCURRENT), beforeFailure);
        // Plan export must not take ownership of the current .hcmerge save path.
        const auto workPath = dir.filePath("work.hcmerge"); window.SaveWork(workPath); QTRY_VERIFY_WITH_TIMEOUT(importAction->isEnabled(), 10000);
        window.ExportDecisions(workPath, true); QTRY_VERIFY_WITH_TIMEOUT(importAction->isEnabled(), 10000);
        QFile protectedWork(workPath); QVERIFY(protectedWork.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(protectedWork.readAll()).object()["kind"].toString(), QString("text-merge-work")); protectedWork.close();
        window.ExportDecisions(path, true); QTRY_VERIFY_WITH_TIMEOUT(importAction->isEnabled(), 10000);
        window.SaveWork(workPath); QTRY_VERIFY_WITH_TIMEOUT(importAction->isEnabled(), 10000);
        QFile work(workPath); QVERIFY(work.open(QIODevice::ReadOnly)); QCOMPARE(QJsonDocument::fromJson(work.readAll()).object()["kind"].toString(), QString("text-merge-work")); work.close();
        action(window, "결과 저장")->trigger(); QTRY_COMPARE_WITH_TIMEOUT(window.ExitCode(), 0, 10000); window.close();
    }
    void reportExportWorkingBuffersAndMergeState()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left.txt"); r.file2_ = dir.filePath("right.txt"); r.semantic_ = "off";
        write(r.file1_, "left\n"); write(r.file2_, "right\n"); CompareWindow window(r); window.show();
        auto* exportAction = window.findChild<QAction*>("exportComparisonReport"); QVERIFY(exportAction);
        QTRY_VERIFY_WITH_TIMEOUT(exportAction->isEnabled(), 10000); auto* left = window.findChild<ScintillaEditBase*>("FILE 1");
        left->send(SCI_INSERTTEXT, 0, reinterpret_cast<sptr_t>("working\n")); QVERIFY(!exportAction->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(exportAction->isEnabled(), 10000); const auto undo = left->send(SCI_GETUNDOCURRENT); const auto text = contents(left);
        const auto path = dir.filePath("compare.json"); window.ExportReport(path); QTRY_VERIFY_WITH_TIMEOUT(exportAction->isEnabled(), 10000);
        QFile report(path); QVERIFY(report.open(QIODevice::ReadOnly)); const auto object = QJsonDocument::fromJson(report.readAll()).object(); report.close();
        QCOMPARE(object["viewState"].toObject()["scope"].toString(), QString("working-buffers"));
        QVERIFY(object["viewState"].toObject()["workingInputs"].toArray()[0].toObject()["modified"].toBool());
        QCOMPARE(object["viewState"].toObject()["workingInputs"].toArray()[0].toObject()["utf8Sha256"].toString(), QString::fromLatin1(QCryptographicHash::hash(text, QCryptographicHash::Sha256).toHex()));
        QCOMPARE(contents(left), text); QCOMPARE(left->send(SCI_GETUNDOCURRENT), undo); QVERIFY(left->send(SCI_GETMODIFY));
        window.ExportReport(r.file1_, true); QTRY_VERIFY(exportAction->isEnabled()); QFile original(r.file1_); QVERIFY(original.open(QIODevice::ReadOnly)); QCOMPARE(original.readAll(), QByteArray("left\n")); original.close();
        left->send(SCI_UNDO); QTRY_VERIFY(!left->send(SCI_GETMODIFY)); window.close();
        r.mode_ = "merge"; r.output_ = dir.filePath("out.txt"); CompareWindow merge(r); merge.show();
        auto* mergeExport = merge.findChild<QAction*>("exportComparisonReport"); QTRY_VERIFY_WITH_TIMEOUT(mergeExport->isEnabled(), 10000);
        auto* output = merge.findChild<ScintillaEditBase*>("RESULT");
        action(merge, "오른쪽 전체 선택")->trigger(); const auto mergeUndo = output->send(SCI_GETUNDOCURRENT);
        merge.ExportReport(dir.filePath("merge.json")); QTRY_VERIFY_WITH_TIMEOUT(mergeExport->isEnabled(), 10000);
        QFile mergeReport(dir.filePath("merge.json")); QVERIFY(mergeReport.open(QIODevice::ReadOnly)); const auto state = QJsonDocument::fromJson(mergeReport.readAll()).object(); mergeReport.close();
        QCOMPARE(state["unresolvedCount"].toInt(), 0); QCOMPARE(state["resolutions"].toArray()[0].toObject()["choice"].toString(), QString("right"));
        QVERIFY(!state["viewState"].toObject()["workingResult"].toObject()["saved"].toBool());
        QCOMPARE(contents(output), QByteArray("right\n")); QCOMPARE(output->send(SCI_GETUNDOCURRENT), mergeUndo); QVERIFY(!QFileInfo::exists(r.output_));
        action(merge, "결과 저장")->trigger(); QTRY_COMPARE_WITH_TIMEOUT(merge.ExitCode(), 0, 10000); merge.close();
    }
    void findAllHighlightsResultsAndInvalidation()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left.cpp"); r.file2_ = dir.filePath("right.cpp"); r.semantic_ = "off"; r.theme_ = "light";
        const auto text = QString::fromUtf8("alpha alphabet Alpha\r\n한글😀 alpha\nlast alpha").toUtf8(); write(r.file1_, text); write(r.file2_, "prefix\n" + text);
        CompareWindow window(r); window.resize(1200, 720); window.show();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("FILE 1"), 10000);
        auto* left = window.findChild<ScintillaEditBase*>("FILE 1"); auto* bar = window.findChild<FindBar*>();
        auto* query = bar->findChild<QLineEdit*>("compareFindText"); auto* status = bar->findChild<QLabel*>("compareFindFeedback");
        auto* rows = window.findChild<QTreeWidget*>("compareFindResults"); auto* dock = window.findChild<QDockWidget*>("compareFindResultsDock");
        auto* word = bar->findChild<QCheckBox*>("compareFindWord"); auto* matchCase = bar->findChild<QCheckBox*>("compareFindCase");
        left->send(SCI_SETSEL, 0, 0); left->send(SCI_SETINDICATORCURRENT, 7); left->send(SCI_SETINDICATORVALUE, 9);
        left->send(SCI_SETTARGETRANGE, 2, 5); left->send(SCI_SETSEARCHFLAGS, SCFIND_MATCHCASE);
        word->setChecked(true); matchCase->setChecked(false); query->setText("alpha"); bar->FindAll();
        QTRY_COMPARE(status->text(), QString("4건 찾음")); QCOMPARE(rows->topLevelItemCount(), 4); QVERIFY(dock->isVisible());
        QCOMPARE(rows->topLevelItem(2)->text(0), QString("2")); QCOMPARE(rows->topLevelItem(2)->text(1), QString("5"));
        QCOMPARE(left->send(SCI_INDICATORVALUEAT, searchMatchIndicator, 0), sptr_t(1));
        QCOMPARE(left->send(SCI_INDICATORVALUEAT, searchMatchIndicator, 6), sptr_t(0));
        QCOMPARE(left->send(SCI_GETINDICATORCURRENT), sptr_t(7)); QCOMPARE(left->send(SCI_GETINDICATORVALUE), sptr_t(9));
        QCOMPARE(left->send(SCI_GETTARGETSTART), sptr_t(2)); QCOMPARE(left->send(SCI_GETTARGETEND), sptr_t(5));
        QCOMPARE(left->send(SCI_GETSEARCHFLAGS), sptr_t(SCFIND_MATCHCASE)); QCOMPARE(left->send(SCI_GETSELECTIONSTART), sptr_t(0));
        QVERIFY(!left->send(SCI_GETMODIFY)); QVERIFY(!left->send(SCI_CANUNDO));
        rows->setCurrentItem(rows->topLevelItem(3)); rows->setFocus(); QTest::keyClick(rows, Qt::Key_Return); QTRY_COMPARE(left->send(SCI_GETSELECTIONSTART), sptr_t(text.lastIndexOf("alpha")));
        bar->Find(false); QTRY_COMPARE(left->send(SCI_GETSELECTIONSTART), sptr_t(0)); QCOMPARE(rows->topLevelItemCount(), 4);
        QCOMPARE(left->send(SCI_INDICATORVALUEAT, searchMatchIndicator, 0), sptr_t(1));
        QTest::qWait(40); QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/find-all-light.png"));
        action(window, "Dark")->setChecked(true); QTest::qWait(40);
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/../HyperCompare/find-all-dark.png"));
        QCOMPARE(rows->topLevelItemCount(), 4); QCOMPARE(contents(left), text);
        left->send(SCI_INSERTTEXT, 0, reinterpret_cast<sptr_t>("edit\n")); QCOMPARE(rows->topLevelItemCount(), 0);
        QCOMPARE(left->send(SCI_INDICATORVALUEAT, searchMatchIndicator, 5), sptr_t(0));
        left->send(SCI_UNDO); QCOMPARE(contents(left), text);
        query->setText(QString::fromUtf8("한글😀")); bar->FindAll(); QTRY_COMPARE(status->text(), QString("1건 찾음"));
        QCOMPARE(rows->topLevelItem(0)->text(0), QString("2")); QVERIFY(rows->topLevelItem(0)->text(2).contains(QString::fromUtf8("한글😀")));
        bar->Close(); QVERIFY(!dock->isVisible()); QCOMPARE(rows->topLevelItemCount(), 0);
        QCOMPARE(left->send(SCI_INDICATORVALUEAT, searchMatchIndicator, text.indexOf(QString::fromUtf8("한글").toUtf8())), sptr_t(0)); window.close();
    }
    void findAllLimitsBoundaryAndCancel()
    {
        QMainWindow window; auto* editor = new ScintillaEditBase(&window); editor->setObjectName("TEXT"); window.setCentralWidget(editor);
        auto* bar = new FindBar(&window); window.addToolBar(Qt::BottomToolBarArea, bar); bar->SetEditors({editor}); window.resize(1100, 600); window.show();
        auto* query = bar->findChild<QLineEdit*>("compareFindText"); auto* status = bar->findChild<QLabel*>("compareFindFeedback");
        auto* rows = window.findChild<QTreeWidget*>("compareFindResults"); bar->findChild<QCheckBox*>("compareFindWord")->setChecked(false);
        setText(*editor, std::string(3000, 'a')); query->setText("a"); bar->FindAll();
        QTRY_COMPARE(status->text(), QString("1000건 · 표시 제한")); QCOMPARE(rows->topLevelItemCount(), 1000);
        QVERIFY(rows->topLevelItem(999)->text(2).size() <= 130);
        QCOMPARE(editor->send(SCI_INDICATORVALUEAT, searchMatchIndicator, 999), sptr_t(1)); QCOMPARE(editor->send(SCI_INDICATORVALUEAT, searchMatchIndicator, 1000), sptr_t(0));
        query->setText("missing"); QCOMPARE(rows->topLevelItemCount(), 0); QCOMPARE(editor->send(SCI_INDICATORVALUEAT, searchMatchIndicator, 0), sptr_t(0));
        bar->FindAll(); QTRY_COMPARE(status->text(), QString("0건 찾음"));
        const auto pattern = QString::fromUtf8("한글😀").toUtf8(); const auto chunk = 262144 / pattern.size();
        QByteArray text(3 * chunk, 'x'); text.replace(chunk - 3, pattern.size(), pattern); text.replace(2 * chunk - 3, pattern.size(), pattern);
        setText(*editor, text.toStdString()); query->setText(QString::fromUtf8(pattern)); bar->FindAll();
        QTRY_COMPARE(status->text(), QString("2건 찾음")); QCOMPARE(rows->topLevelItem(0)->data(0, Qt::UserRole).toLongLong(), qlonglong(chunk - 3));
        QCOMPARE(rows->topLevelItem(1)->data(0, Qt::UserRole).toLongLong(), qlonglong(2 * chunk - 3));
        query->setText("x"); bar->FindAll(); bar->Close(); QTest::qWait(20); QCOMPARE(rows->topLevelItemCount(), 0);
        bar->FindAll(); bar->SetBusy(true); QTest::qWait(20); QCOMPARE(rows->topLevelItemCount(), 0); QCOMPARE(status->text(), QString("검색 중단"));
        bar->SetBusy(false); bar->SetEditors({}); QVERIFY(!bar->isVisible()); window.close();
    }
    void findNavigationOptionsAndUnicode()
    {
        Preferences{}.SetValue("view/alignSourceRows", true);
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left.cpp"); r.file2_ = dir.filePath("right.cpp"); r.theme_ = "light";
        const QByteArray text = QString::fromUtf8("Alpha alphabet alpha\r\n한글😀 Straße\r\nalpha .*").toUtf8();
        write(r.file1_, text); write(r.file2_, "prefix\n" + text);
        CompareWindow window(r); window.show(); window.activateWindow();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("FILE 1"), 10000);
        auto* left = window.findChild<ScintillaEditBase*>("FILE 1"); auto* right = window.findChild<ScintillaEditBase*>("FILE 2");
        auto* bar = window.findChild<FindBar*>(); auto* query = bar->findChild<QLineEdit*>("compareFindText");
        auto* scope = bar->findChild<QComboBox*>("compareFindScope"); auto* status = bar->findChild<QLabel*>("compareFindFeedback");
        auto* matchCase = bar->findChild<QCheckBox*>("compareFindCase"); auto* word = bar->findChild<QCheckBox*>("compareFindWord");
        QVERIFY(!bar->isVisible()); left->setFocus(); left->send(SCI_SETSEL, 0, 0);
        left->send(SCI_SETTARGETRANGE, 2, 5); left->send(SCI_SETSEARCHFLAGS, SCFIND_MATCHCASE);
        QTest::keyClick(left, Qt::Key_F, Qt::ControlModifier); QTRY_VERIFY(query->hasFocus());
        QCOMPARE(scope->currentText(), QString("FILE 1")); query->setText("alpha");
        QTest::keyClick(query, Qt::Key_Return); QTRY_COMPARE(left->send(SCI_GETSELECTIONSTART), sptr_t(0));
        QTRY_COMPARE(left->send(SCI_GETSELECTIONEND), sptr_t(5));
        QTest::keyClick(query, Qt::Key_F3); QTRY_COMPARE(left->send(SCI_GETSELECTIONSTART), sptr_t(6));
        word->setChecked(true); QTest::keyClick(query, Qt::Key_F3);
        QTRY_COMPARE(left->send(SCI_GETSELECTIONSTART), sptr_t(text.indexOf(" alpha\r") + 1));
        matchCase->setChecked(true); left->send(SCI_SETSEL, 0, 0); QTest::keyClick(query, Qt::Key_F3);
        QTRY_COMPARE(left->send(SCI_GETSELECTIONSTART), sptr_t(text.indexOf(" alpha\r") + 1));
        left->send(SCI_SETSEL, 0, 0); QTest::keyClick(query, Qt::Key_Return, Qt::ShiftModifier);
        QTRY_COMPARE(left->send(SCI_GETSELECTIONSTART), sptr_t(text.lastIndexOf("alpha"))); QCOMPARE(status->text(), QString("끝에서 계속 찾음"));
        matchCase->setChecked(false); QTest::keyClick(query, Qt::Key_F3);
        QTRY_COMPARE(left->send(SCI_GETSELECTIONSTART), sptr_t(0)); QCOMPARE(status->text(), QString("처음부터 계속 찾음"));
        word->setChecked(false); query->setText(QString::fromUtf8("한글😀")); QTest::keyClick(query, Qt::Key_Return);
        const auto unicode = QString::fromUtf8("한글😀").toUtf8();
        QTRY_COMPARE(left->send(SCI_GETSELECTIONSTART), sptr_t(text.indexOf(unicode)));
        QCOMPARE(left->send(SCI_GETSELECTIONEND), sptr_t(text.indexOf(unicode) + unicode.size()));
        query->setText("STRASSE"); QTest::keyClick(query, Qt::Key_Return);
        const auto street = QString::fromUtf8("Straße").toUtf8();
        QTRY_COMPARE(left->send(SCI_GETSELECTIONSTART), sptr_t(text.indexOf(street)));
        QCOMPARE(left->send(SCI_GETSELECTIONEND), sptr_t(text.indexOf(street) + street.size()));
        query->setText(".*"); QTest::keyClick(query, Qt::Key_Return);
        QTRY_COMPARE(left->send(SCI_GETSELECTIONSTART), sptr_t(text.indexOf(".*")));
        const auto selection = left->send(SCI_GETSELECTIONSTART);
        query->setText("not-present"); QTest::keyClick(query, Qt::Key_Return); QTRY_COMPARE(status->text(), QString("일치 없음"));
        QCOMPARE(left->send(SCI_GETSELECTIONSTART), selection); QCOMPARE(left->send(SCI_GETTARGETSTART), sptr_t(2));
        QCOMPARE(left->send(SCI_GETTARGETEND), sptr_t(5)); QCOMPARE(left->send(SCI_GETSEARCHFLAGS), sptr_t(SCFIND_MATCHCASE));
        QTest::keyClick(query, Qt::Key_Escape); QTRY_VERIFY(!bar->isVisible()); QTRY_VERIFY(left->hasFocus());
        right->setFocus(); right->send(SCI_SETSEL, 0, 0); QTRY_COMPARE(scope->currentText(), QString("FILE 2"));
        query->setText(QString::fromUtf8("한글😀")); QTest::keyClick(right, Qt::Key_F3);
        QTRY_COMPARE(right->send(SCI_GETSELECTIONSTART), sptr_t(7 + text.indexOf(unicode)));
        QCOMPARE(left->send(SCI_GETSELECTIONSTART), selection);
        QVERIFY(bar->isVisible()); window.repaint(); QTest::qWait(40); QVERIFY(window.grab().save("find-light.png"));
        action(window, "Dark")->setChecked(true); window.repaint(); QTest::qWait(40); QVERIFY(window.grab().save("find-dark.png"));
        QTest::keyClick(right, Qt::Key_Escape); QTRY_VERIFY(!bar->isVisible());
        QCOMPARE(contents(left), text); QCOMPARE(contents(right), "prefix\n" + text);
        QVERIFY(!left->send(SCI_CANUNDO)); QVERIFY(!right->send(SCI_GETMODIFY)); window.close();
    }
    void findChunkBoundariesCancellationAndEmpty()
    {
        QMainWindow window; auto* editor = new ScintillaEditBase(&window); editor->setObjectName("TEXT"); window.setCentralWidget(editor);
        auto* bar = new FindBar(&window); window.addToolBar(Qt::BottomToolBarArea, bar);
        bar->SetEditors({editor}); window.resize(1000, 500); window.show();
        auto* query = bar->findChild<QLineEdit*>("compareFindText"); auto* status = bar->findChild<QLabel*>("compareFindFeedback");
        const auto pattern = QString::fromUtf8("한글😀").toUtf8(); const int chunk = 262144 / pattern.size();
        QByteArray text(3 * chunk, 'x'); for (int i = 79; i < text.size(); i += 80) text[i] = '\n';
        const int first = chunk - 3, last = 2 * chunk - 3; text.replace(first, pattern.size(), pattern); text.replace(last, pattern.size(), pattern);
        setText(*editor, text.toStdString()); query->setText(QString::fromUtf8(pattern)); bar->Find(false);
        QTRY_COMPARE(editor->send(SCI_GETSELECTIONSTART), sptr_t(first));
        editor->send(SCI_SETSEL, text.size(), text.size()); bar->Find(true);
        QTRY_COMPARE(editor->send(SCI_GETSELECTIONSTART), sptr_t(last));
        // A caret inside a match must still find it when wrapping in either direction.
        setText(*editor, "hello"); editor->send(SCI_SETSEL, 0, 5);
        editor->send(SCI_SETSELECTIONNCARETVIRTUALSPACE, 0, 4096); bar->Open();
        QCOMPARE(query->text(), QString("hello")); // Only document bytes seed the query.
        editor->send(SCI_SETSEL, 2, 2); bar->Find(false);
        QTRY_COMPARE(editor->send(SCI_GETSELECTIONEND), sptr_t(5)); QCOMPARE(status->text(), QString("처음부터 계속 찾음"));
        editor->send(SCI_SETSEL, 2, 2); bar->Find(true); QTRY_COMPARE(editor->send(SCI_GETSELECTIONSTART), sptr_t(0));
        QCOMPARE(status->text(), QString("끝에서 계속 찾음"));
        setText(*editor, ""); bar->Find(false); QTRY_COMPARE(status->text(), QString("일치 없음"));
        QByteArray large(4 * 1024 * 1024, 'a'); for (int i = 2047; i < large.size(); i += 2048) large[i] = '\n';
        setText(*editor, large.toStdString()); query->setText("retained"); editor->send(SCI_SELECTALL); bar->Open();
        QCOMPARE(query->text(), QString("retained")); // Large selection is not used as the query.
        editor->send(SCI_SETSEL, 0, 0); query->setText(QString(255, 'a') + 'b'); bar->Find(false);
        bool yielded = false; QElapsedTimer elapsed; elapsed.start();
        const auto connection = connect(bar->findChild<QTimer*>(), &QTimer::timeout, bar, [&] { yielded = true; bar->Close(); });
        QTRY_VERIFY(yielded); QVERIFY(!bar->isVisible()); QCOMPARE(editor->send(SCI_GETCURRENTPOS), sptr_t(0));
        disconnect(connection); qInfo("Search first chunk and close on 4 MiB repetitive text / 256-character query: %lld ms", elapsed.elapsed());
        query->setText("a"); bar->Find(false); editor->send(SCI_INSERTTEXT, 0, reinterpret_cast<sptr_t>("changed"));
        QTest::qWait(30); QVERIFY(status->text().isEmpty());
        bar->Find(false); bar->SetBusy(true); QTest::qWait(20); QCOMPARE(status->text(), QString("검색 중단"));
        bar->SetBusy(false); bar->Find(false); bar->SetEditors({}); delete window.takeCentralWidget();
        QTest::qWait(30); QVERIFY(!bar->isVisible()); bar->Find(false); // Deleted target is never dereferenced.
    }
    void findMergeResultAndRecompare()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left.cpp");
        r.file2_ = dir.filePath("right.cpp"); r.base_ = dir.filePath("base.cpp"); r.output_ = dir.filePath("out.cpp");
        write(r.file1_, "head\nleft needle\nend"); write(r.file2_, "head\nright needle\nend"); write(r.base_, "head\nbase needle\nend");
        CompareWindow window(r); window.show(); window.activateWindow();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("RESULT"), 10000);
        auto* output = window.findChild<ScintillaEditBase*>("RESULT"); auto* left = window.findChild<ScintillaEditBase*>("LEFT");
        auto* base = window.findChild<ScintillaEditBase*>("BASE"); auto* bar = window.findChild<FindBar*>();
        auto* query = bar->findChild<QLineEdit*>("compareFindText"); auto* scope = bar->findChild<QComboBox*>("compareFindScope");
        auto* feedback = bar->findChild<QLabel*>("compareFindFeedback"); auto* tree = window.findChild<QTreeWidget*>("compareChanges");
        QCOMPARE(scope->count(), 5); action(window, "왼쪽 전체 선택")->trigger();
        output->send(SCI_INSERTTEXT, 0, reinterpret_cast<sptr_t>("manual needle\n")); output->send(SCI_SETSEL, 0, 0); output->setFocus();
        QTRY_COMPARE(scope->currentText(), QString("RESULT"));
        const auto before = contents(output); const auto undo = output->send(SCI_GETUNDOCURRENT); const auto resolution = tree->topLevelItem(0)->text(3);
        query->setText("needle"); bar->Find(false); QTRY_COMPARE(output->send(SCI_GETSELECTIONSTART), sptr_t(7));
        QCOMPARE(output->send(SCI_GETUNDOCURRENT), undo); QCOMPARE(tree->topLevelItem(0)->text(3), resolution); QCOMPARE(contents(output), before);
        scope->setCurrentIndex(2); bar->Find(false); QTRY_COMPARE(base->send(SCI_GETSELECTIONSTART), sptr_t(10));
        QCOMPARE(output->send(SCI_GETUNDOCURRENT), undo);
        scope->setCurrentIndex(0); query->setText("missing"); bar->Find(false);
        write(r.file1_, "new needle\nhead\nleft needle\nend"); action(window, "다시 비교")->trigger();
        QVERIFY(!action(window, "다음 찾기")->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(!action(window, "취소")->isEnabled(), 10000);
        QCOMPARE(contents(output), before); QCOMPARE(output->send(SCI_GETUNDOCURRENT), undo); QVERIFY(feedback->text() != "검색 중…");
        left->send(SCI_SETSEL, 0, 0); query->setText("new needle"); bar->Find(false); QTRY_COMPARE(left->send(SCI_GETSELECTIONEND), sptr_t(10));
        action(window, "전체 수동 완료")->trigger(); action(window, "결과 저장")->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(window.ExitCode(), 0, 10000);
        scope->setCurrentIndex(3); query->setText("needle"); bar->Find(false);
        QTRY_COMPARE(output->send(SCI_GETSELECTIONSTART), sptr_t(before.lastIndexOf("needle"))); QCOMPARE(window.ExitCode(), 0);
        QFile saved(r.output_); QVERIFY(saved.open(QIODevice::ReadOnly)); QCOMPARE(saved.readAll(), before); window.close();
    }
    void largeBinaryProgressAndInteraction()
    {
        QTemporaryDir Dir;
        Request Input; Input.timeoutMs_ = 0;
        Input.file1_ = Dir.filePath("left.mkv"); Input.file2_ = Dir.filePath("right.mkv");
        constexpr qint64 Size = 256 * 1024 * 1024;
        for (const auto& Path : {Input.file1_, Input.file2_}) {
            QFile File(Path); QVERIFY(File.open(QIODevice::WriteOnly));
            QVERIFY(File.resize(Size)); QVERIFY(File.seek(0));
            QCOMPARE(File.write(QByteArray::fromHex("1a45dfa3000102")), qint64(7));
            if (Path == Input.file2_) {
                QVERIFY(File.seek(6)); QCOMPARE(File.write("y", 1), qint64(1));
                QVERIFY(File.seek(Size - 1)); QCOMPARE(File.write("x", 1), qint64(1));
            }
        }
        CompareWindow Window(Input); Window.show();
        auto* Status = Window.findChild<QLabel*>("compareStatus"); QVERIFY(Status);
        int Ticks = 0; bool SawProgress = false, SawComparedPrefix = false;
        qint64 LongestGap = 0, FirstPrefix = 0, LargestPrefix = 0;
        QElapsedTimer Elapsed; Elapsed.start(); qint64 Last = 0;
        QTimer Interaction; Interaction.setInterval(20);
        connect(&Interaction, &QTimer::timeout, &Window, [&] {
            const auto Now = Elapsed.elapsed(); LongestGap = std::max(LongestGap, Now - Last); Last = Now;
            ++Ticks; SawProgress |= Status->text().contains('%') && Status->text().contains("Hex");
            Window.move(80 + Ticks % 3, 80 + Ticks % 2);
            Window.resize(1100 + Ticks % 3, 720 + Ticks % 2);
            QTest::mouseClick(Status, Qt::LeftButton);
            if (auto* Hex = Window.findChild<HexCompareView*>("hc.compare.hex")) {
                if (auto* Pane = Hex->findChild<QWidget*>("hexPane0")) {
                    Pane->setFocus();
                    const auto Preview = Hex->Comparison();
                    SawComparedPrefix |= Preview->pending_ && Preview->length_ < Size && Preview->different_ == 1 &&
                        Pane->isVisible() && Pane->accessibleDescription().contains("UInt8=26");
                    if (Preview->pending_ && Preview->length_ < Size) {
                        if (!FirstPrefix) FirstPrefix = Preview->length_;
                        LargestPrefix = std::max(LargestPrefix, Preview->length_);
                    }
                }
            }
        });
        Interaction.start();
        QTRY_VERIFY_WITH_TIMEOUT(Window.findChild<HexCompareView*>("hc.compare.hex"), 60000);
        auto* Hex = Window.findChild<HexCompareView*>("hc.compare.hex");
        QTRY_VERIFY_WITH_TIMEOUT(!Hex->Busy() && !Hex->Comparison()->pending_, 60000);
        Interaction.stop();
        QVERIFY(SawProgress); QVERIFY(SawComparedPrefix); QVERIFY(LargestPrefix > FirstPrefix); QVERIFY(Ticks >= 3);
        QVERIFY2(LongestGap < 2000, qPrintable(QString("UI event gap: %1 ms").arg(LongestGap)));
        QCOMPARE(Hex->Comparison()->length_, Size);
        QCOMPARE(Hex->Comparison()->different_, qint64(2)); QVERIFY(!Hex->Dirty());
        // A GUI request with timeout 0 must also work for subsequent Hex operations.
        Hex->NavigateDifference(1); QTRY_VERIFY_WITH_TIMEOUT(!Hex->Busy(), 10000);
        QVERIFY(!Status->text().contains("Timeout"));
        Window.close();

        CompareWindow Canceled(Input); Canceled.show();
        auto* CancelStatus = Canceled.findChild<QLabel*>("compareStatus");
        QTRY_VERIFY_WITH_TIMEOUT(CancelStatus->text().contains('%') &&
            Canceled.findChild<HexCompareView*>("hc.compare.hex"), 30000);
        Canceled.close();
        QTRY_VERIFY_WITH_TIMEOUT(!Canceled.isVisible(), 10000);
    }
    void largeTextPreviewDuringRead()
    {
        QTemporaryDir dir;
        Request request; request.file1_ = dir.filePath("left.txt"); request.file2_ = dir.filePath("right.txt");
        const QByteArray chunk = (QByteArray(240, 'x') + '\n').repeated(4096);
        for (const auto& path : {request.file1_, request.file2_}) {
            QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("start\n"), qint64(6));
            for (int i = 0; i < 36; ++i) QCOMPARE(file.write(chunk), qint64(chunk.size()));
            if (path == request.file2_) QCOMPARE(file.write("end\n"), qint64(4));
        }
        CompareWindow window(request); window.show();
        bool sawSource = false;
        QTimer timer; timer.setInterval(10);
        connect(&timer, &QTimer::timeout, &window, [&] {
            if (auto* source = window.findChild<QPlainTextEdit*>("comparePreviewText0"))
                sawSource |= source->isVisible() && source->isReadOnly() && source->document()->firstBlock().text() == "start";
        });
        timer.start();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("largeTextLeft"), 40000);
        QVERIFY(sawSource);
        QVERIFY(!window.findChild<QWidget*>("hc.compare.preview"));
        auto* left = window.findChild<ScintillaEditBase*>("largeTextLeft");
        QVERIFY(left);
        QTRY_COMPARE(contents(left).left(6), QByteArray("start\n"));
        window.close();
    }
    void binaryComparisonWindow()
    {
        QTemporaryDir Dir; Request Input; Input.file1_ = Dir.filePath("left.mkv"); Input.file2_ = Dir.filePath("right.mkv");
        write(Input.file1_, QByteArray::fromHex("1a45dfa3000102")); write(Input.file2_, QByteArray::fromHex("1a45dfa3000103"));
        CompareWindow Window(Input); Window.show();
        QTRY_VERIFY_WITH_TIMEOUT(Window.findChild<HexCompareView*>("hc.compare.hex"), 10000);
        auto* Hex = Window.findChild<HexCompareView*>("hc.compare.hex");
        QTRY_VERIFY_WITH_TIMEOUT(!Hex->Busy(), 10000);
        QVERIFY(Hex->findChild<QWidget*>("hexPane0")); QVERIFY(Hex->findChild<QWidget*>("hexOverview"));
        QVERIFY(!Hex->Dirty()); Hex->NavigateDifference(1); QTRY_VERIFY(!Hex->Busy());
        Window.close();
    }
    void alignedSourceRowsAndEngineBoundaries()
    {
        const std::vector<std::pair<std::string, std::string>> cases{
            {"a\r\nb\nc\nz", "prefix\na\r\nB\nC\nD\nz\ntail"}, {"", "one\ntwo\n"}, {"one", ""},
            {"", ""}, {"a\n", "a\nextra"}, {"a", "a\nextra\n"}, {"a\nb\n", "b\n"},
            {"한글😀\r\n끝", "머리\n한글😀\r\n추가\n끝"}};
        for (const auto& [a, b] : cases)
        {
            ScintillaEditBase left, right; left.resize(400, 250); right.resize(400, 250);
            setText(left, a); setText(right, b); left.send(SCI_SETREADONLY, 1); right.send(SCI_SETREADONLY, 1);
            auto map = std::make_shared<AlignmentMap>(AlignmentMap::Build(SplitLines(a).size(), SplitLines(b).size(), Diff(a, b)));
            ScrollSynchronizer scroll(&left, &right, map, &left); scroll.SetAligned(true); scroll.SetEnabled(true);
            left.show(); right.show(); QTest::qWait(20);
            const std::array<ScintillaEditBase*, 2> editors{&left, &right};
            for (unsigned side = 0; side < 2; ++side)
            {
                auto* editor = editors[side];
                for (std::size_t line = 0; line < map->LineCount(side); ++line)
                    QCOMPARE(editor->send(SCI_VISIBLEFROMDOCLINE, line), sptr_t(map->DisplayRow(side, line)));
                // Both panes include one EOF display row, even without a final newline.
                const auto count = editor->send(SCI_GETLINECOUNT);
                QCOMPARE(editor->send(SCI_VISIBLEFROMDOCLINE, uptr_t(count)), sptr_t(map->RowCount() + 1));
                editor->send(SCI_SELECTALL);
                QByteArray selected(qsizetype(editor->send(SCI_GETSELTEXT)) + 1, '\0');
                editor->send(SCI_GETSELTEXT, 0, reinterpret_cast<sptr_t>(selected.data())); selected.chop(1);
                QCOMPARE(selected, QByteArray::fromStdString(side ? b : a));
                QCOMPARE(editor->send(SCI_GETMODIFY), sptr_t(0)); QCOMPARE(editor->send(SCI_CANUNDO), sptr_t(0));
            }
            // Enabling the observer does not choose a leader; establish the
            // initial common view as the window does before testing gestures.
            scroll.Synchronize(0);
            for (std::size_t row = 0; row <= map->RowCount(); ++row)
            {
                left.verticalScrollBar()->setValue(int(row));
                QTRY_VERIFY2_WITH_TIMEOUT(right.send(SCI_GETFIRSTVISIBLELINE) == sptr_t(row),
                    qPrintable(QString("a=%1 b=%2 row=%3 left=%4 right=%5 bar=%6")
                        .arg(QString::fromStdString(a), QString::fromStdString(b)).arg(row)
                        .arg(left.send(SCI_GETFIRSTVISIBLELINE)).arg(right.send(SCI_GETFIRSTVISIBLELINE)).arg(left.verticalScrollBar()->value())), 1000);
            }
            scroll.Reveal(0, 0); QCOMPARE(left.send(SCI_GETFIRSTVISIBLELINE), sptr_t(0));
            if (left.send(GetLeadingRows))
            {
                QCOMPARE(left.send(SCI_POSITIONFROMPOINTCLOSE, 80, 1), sptr_t(-1));
                QTest::mouseClick(left.viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(80, 1));
                QCOMPARE(left.send(SCI_GETCURRENTPOS), sptr_t(0));
            }
            scroll.SetAligned(false);
            for (auto* editor : editors)
            {
                QCOMPARE(editor->send(GetLeadingRows), sptr_t(0));
                const auto count = editor->send(SCI_GETLINECOUNT);
                QCOMPARE(editor->send(SCI_VISIBLEFROMDOCLINE, uptr_t(count)), count);
            }
            QCOMPARE(contents(&left), QByteArray::fromStdString(a)); QCOMPARE(contents(&right), QByteArray::fromStdString(b));
        }
        // A large gap must neither overflow Scintilla's 16-bit annotation count
        // nor allocate/scan an annotation string for every painted blank row.
        ScintillaEditBase editor; setText(editor, "first\nlast"); editor.send(SCI_SETREADONLY, 1); editor.resize(500, 300); editor.show();
        QTest::qWait(20); QElapsedTimer timer; timer.start();
        QCOMPARE(editor.send(SetLeadingRows, 90000), sptr_t(0)); QCOMPARE(editor.send(SetTrailingRows, 0, 150000), sptr_t(0));
        QCOMPARE(editor.send(SCI_VISIBLEFROMDOCLINE, 1), sptr_t(240001));
        editor.send(SCI_SETFIRSTVISIBLELINE, 200000); editor.repaint(); QTest::qWait(20);
        QCOMPARE(editor.send(SCI_DOCLINEFROMVISIBLE, 200000), sptr_t(0));
        editor.send(SCI_STYLESETSIZE, STYLE_DEFAULT, 19); editor.repaint(); QTest::qWait(20);
        QCOMPARE(editor.send(SCI_VISIBLEFROMDOCLINE, 1), sptr_t(240001));
        qInfo("Sparse padding: 90000 leading + 150000 trailing rows, layout/paint/font change %lld ms (including 40 ms waits)", timer.elapsed());
        editor.send(ClearPaddingRows); QCOMPARE(editor.send(SCI_VISIBLEFROMDOCLINE, 1), sptr_t(1));
        QCOMPARE(editor.send(SetLeadingRows, 2000001), sptr_t(-1));
        editor.send(SCI_SETREADONLY, 0); QCOMPARE(editor.send(SetLeadingRows, 2), sptr_t(0));
        editor.send(ClearPaddingRows); editor.send(SCI_SETWRAPMODE, SC_WRAP_WORD); QCOMPARE(editor.send(SetLeadingRows, 2), sptr_t(-1));
        QCOMPARE(contents(&editor), QByteArray("first\nlast")); QCOMPARE(editor.send(SCI_CANUNDO), sptr_t(0));
    }
    void alignedWindowRecompareAndSave()
    {
        Preferences{}.Remove("view/alignSourceRows"); // Product default: enabled.
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left.cpp");
        r.file2_ = dir.filePath("right.cpp"); r.output_ = dir.filePath("out.cpp"); r.theme_ = "light";
        const auto text = lines(0, 120); write(r.file1_, text);
        write(r.file2_, lines(0, 5, "prefix") + lines(0, 40) + lines(0, 7, "insert") + lines(40, 120));
        CompareWindow window(r); window.show(); window.activateWindow();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("RESULT"), 10000);
        auto* left = window.findChild<ScintillaEditBase*>("LEFT"); auto* right = window.findChild<ScintillaEditBase*>("RIGHT");
        auto* output = window.findChild<ScintillaEditBase*>("RESULT"); auto* cancel = action(window, "취소");
        auto* aligned = action(window, "왼쪽·오른쪽 표시 줄 정렬"); QVERIFY(aligned && aligned->isChecked());
        action(window, "왼쪽·오른쪽 스크롤 동기화")->setChecked(true);
        QTRY_COMPARE(left->send(SCI_VISIBLEFROMDOCLINE, 40), sptr_t(52));
        QCOMPARE(right->send(SCI_VISIBLEFROMDOCLINE, 52), sptr_t(52));
        left->verticalScrollBar()->setValue(47); QTRY_COMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(47));
        const auto leftPos = left->send(SCI_POSITIONFROMLINE, 40), rightPos = right->send(SCI_POSITIONFROMLINE, 52);
        QCOMPARE(left->send(SCI_POINTYFROMPOSITION, 0, leftPos), right->send(SCI_POINTYFROMPOSITION, 0, rightPos));
        output->send(SCI_INSERTTEXT, 0, reinterpret_cast<sptr_t>("manual\n"));
        const auto result = contents(output); const auto undo = output->send(SCI_GETUNDOCURRENT);
        action(window, "Dark")->setChecked(true); window.repaint(); QTest::qWait(40);
        QVERIFY(window.grab().save("aligned-rows-dark.png"));
        QCOMPARE(left->send(SCI_POINTYFROMPOSITION, 0, leftPos), right->send(SCI_POINTYFROMPOSITION, 0, rightPos));
        action(window, "Dark")->setChecked(false); left->verticalScrollBar()->setValue(0); window.repaint(); QTest::qWait(40);
        QVERIFY(window.grab().save("aligned-rows-light.png"));
        action(window, "다음 차이")->trigger();
        QCOMPARE(left->send(SCI_GETFIRSTVISIBLELINE), sptr_t(45)); QCOMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(45));
        action(window, "다음 차이")->trigger();
        QCOMPARE(left->send(SCI_GETFIRSTVISIBLELINE), sptr_t(0)); QCOMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(0));
        left->setFocus(); QTest::keyClick(left, Qt::Key_PageDown);
        QTRY_COMPARE(left->send(SCI_GETFIRSTVISIBLELINE), right->send(SCI_GETFIRSTVISIBLELINE));
        aligned->setChecked(false); QCOMPARE(left->send(SCI_VISIBLEFROMDOCLINE, 40), sptr_t(40));
        aligned->setChecked(true); QCOMPARE(left->send(SCI_VISIBLEFROMDOCLINE, 40), sptr_t(52));
        QCOMPARE(contents(output), result); QCOMPARE(output->send(SCI_GETUNDOCURRENT), undo);
        write(r.file1_, text); write(r.file2_, lines(0, 3, "new") + text);
        action(window, "다시 비교")->trigger(); QTRY_VERIFY_WITH_TIMEOUT(!cancel->isEnabled(), 10000);
        QCOMPARE(left->send(GetLeadingRows), sptr_t(3)); QCOMPARE(left->send(SCI_VISIBLEFROMDOCLINE, 40), sptr_t(43));
        QCOMPARE(contents(output), result); QCOMPARE(output->send(SCI_GETUNDOCURRENT), undo);
        QVERIFY(QFile::rename(r.file2_, r.file2_ + ".away")); action(window, "다시 비교")->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(!cancel->isEnabled(), 10000); QCOMPARE(left->send(SCI_VISIBLEFROMDOCLINE, 40), sptr_t(43));
        QVERIFY(QFile::rename(r.file2_ + ".away", r.file2_)); action(window, "전체 수동 완료")->trigger();
        action(window, "결과 저장")->trigger(); QTRY_COMPARE_WITH_TIMEOUT(window.ExitCode(), 0, 10000);
        QFile file(r.output_); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), result);
        QCOMPARE(contents(left), text); window.close();
    }
    void sourceScrollCorrespondenceAndNavigation()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left.cpp"); r.file2_ = dir.filePath("right.cpp");
        const auto leftText = lines(0, 260);
        const auto rightText = lines(0, 17, "prefix") + lines(0, 80) + lines(0, 7, "replacement") + lines(83, 160) + lines(170, 260) + lines(0, 9, "tail");
        write(r.file1_, leftText); write(r.file2_, rightText);
        CompareWindow window(r); window.show(); window.activateWindow();
        auto* tree = window.findChild<QTreeWidget*>("compareChanges"); QTRY_COMPARE_WITH_TIMEOUT(tree->topLevelItemCount(), 4, 10000);
        auto* left = window.findChild<ScintillaEditBase*>("FILE 1"); auto* right = window.findChild<ScintillaEditBase*>("FILE 2");
        QVERIFY(left && right); auto* sync = action(window, "왼쪽·오른쪽 스크롤 동기화"); QVERIFY(sync && sync->isEnabled());
        sync->setChecked(true); left->send(SCI_SETSEL, 2, 8); right->send(SCI_SETSEL, 4, 12);
        left->verticalScrollBar()->setValue(30);
        QTRY_COMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(47)); QCOMPARE(left->send(SCI_GETFIRSTVISIBLELINE), sptr_t(30));
        left->send(SCI_SETXOFFSET, 240); QTRY_COMPARE(right->send(SCI_GETXOFFSET), sptr_t(240));
        right->horizontalScrollBar()->setValue(120); QTRY_COMPARE(left->send(SCI_GETXOFFSET), sptr_t(120));
        QCOMPARE(left->send(SCI_GETCURRENTPOS), sptr_t(8)); QCOMPARE(right->send(SCI_GETCURRENTPOS), sptr_t(12));
        left->verticalScrollBar()->setValue(50); right->verticalScrollBar()->setValue(110);
        QTRY_COMPARE(left->send(SCI_GETFIRSTVISIBLELINE), sptr_t(89)); QCOMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(110));
        // The reverse map of 81 is 99; delayed target notifications must not move 100 back to 99.
        right->verticalScrollBar()->setValue(100); QTRY_COMPARE(left->send(SCI_GETFIRSTVISIBLELINE), sptr_t(81));
        for (int i = 0; i < 3; ++i) { left->repaint(); right->repaint(); QTest::qWait(20); QCOMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(100)); }
        right->verticalScrollBar()->setValue(5); QTRY_COMPARE(left->send(SCI_GETFIRSTVISIBLELINE), sptr_t(0));
        QTest::qWait(30); QCOMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(5));
        sync->setChecked(false); left->verticalScrollBar()->setValue(60); QTest::qWait(30);
        QCOMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(5));
        left->setFocus(); sync->setChecked(true); QTRY_COMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(77));
        // Navigation anchors both starts explicitly, including a zero-length BOF insertion.
        QTest::keyClick(&window, Qt::Key_F7, Qt::ShiftModifier); QTRY_COMPARE(tree->indexOfTopLevelItem(tree->currentItem()), 3);
        QCOMPARE(left->send(SCI_GETFIRSTVISIBLELINE), sptr_t(260)); QCOMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(271));
        QTest::keyClick(&window, Qt::Key_F7); QTRY_COMPARE(tree->indexOfTopLevelItem(tree->currentItem()), 0);
        QCOMPARE(left->send(SCI_GETFIRSTVISIBLELINE), sptr_t(0)); QCOMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(0));
        QTest::qWait(30); QCOMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(0));
        QTest::keyClick(&window, Qt::Key_F7); QTRY_COMPARE(tree->indexOfTopLevelItem(tree->currentItem()), 1);
        QCOMPARE(left->send(SCI_GETFIRSTVISIBLELINE), sptr_t(80)); QCOMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(97));
        QTest::keyClick(&window, Qt::Key_F7, Qt::ShiftModifier); QTRY_COMPARE(tree->indexOfTopLevelItem(tree->currentItem()), 0);
        action(window, "다음 차이")->trigger(); left->setFocus(); QTest::keyClick(left, Qt::Key_PageDown);
        const auto map = AlignmentMap::Build(260, 280, Diff(leftText.toStdString(), rightText.toStdString()));
        QTRY_COMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(map.MapLine(0, std::size_t(left->send(SCI_GETFIRSTVISIBLELINE)))));
        const auto oldTop = left->send(SCI_GETFIRSTVISIBLELINE); const QPoint point(80, 80);
        QWheelEvent wheel(point, left->viewport()->mapToGlobal(point), {}, QPoint(0, -120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(left->viewport(), &wheel); QTRY_VERIFY(left->send(SCI_GETFIRSTVISIBLELINE) > oldTop);
        QTRY_COMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(map.MapLine(0, std::size_t(left->send(SCI_GETFIRSTVISIBLELINE)))));
        left->verticalScrollBar()->setValue(259); QTRY_COMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(270));
        left->verticalScrollBar()->setValue(260); QTRY_COMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(280));
        left->verticalScrollBar()->setValue(120); QTRY_COMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(141));
        action(window, "Dark")->setChecked(false); QTest::qWait(50);
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/scroll-sync-light.png"));
        action(window, "Dark")->setChecked(true); QTest::qWait(50);
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/scroll-sync-dark.png"));
        QCOMPARE(contents(left), leftText); QCOMPARE(contents(right), rightText);
        left->send(SCI_SELECTALL); QByteArray selection(leftText.size() + 1, '\0');
        left->send(SCI_GETSELTEXT, 0, reinterpret_cast<sptr_t>(selection.data())); selection.chop(1); QCOMPARE(selection, leftText);
        QVERIFY(!left->send(SCI_GETMODIFY)); QVERIFY(!left->send(SCI_CANUNDO)); window.close();
    }
    void sourceScrollEmptyAndRecompare()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right"); r.output_ = dir.filePath("out");
        write(r.file1_, {}); write(r.file2_, lines(0, 100));
        CompareWindow window(r); window.show(); QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("RESULT"), 10000);
        auto* left = window.findChild<ScintillaEditBase*>("LEFT"); auto* right = window.findChild<ScintillaEditBase*>("RIGHT");
        auto* output = window.findChild<ScintillaEditBase*>("RESULT"); auto* cancel = action(window, "취소");
        right->verticalScrollBar()->setValue(50); QTest::qWait(50); QCOMPARE(left->send(SCI_GETFIRSTVISIBLELINE), sptr_t(0));
        QCOMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(50)); QCOMPARE(contents(left), QByteArray());
        action(window, "오른쪽 전체 선택")->trigger(); const auto resultText = contents(output); const auto undo = output->send(SCI_GETUNDOCURRENT);
        output->verticalScrollBar()->setValue(40); const auto resultTop = output->send(SCI_GETFIRSTVISIBLELINE);
        right->verticalScrollBar()->setValue(60); QTest::qWait(30); QCOMPARE(output->send(SCI_GETFIRSTVISIBLELINE), resultTop);
        action(window, "다음 차이")->trigger(); QCOMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(0));
        write(r.file1_, lines(0, 100)); write(r.file2_, lines(0, 20, "inserted") + lines(0, 100));
        action(window, "다시 비교")->trigger(); QTRY_VERIFY_WITH_TIMEOUT(!cancel->isEnabled(), 10000);
        left->verticalScrollBar()->setValue(40); QTRY_COMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(60));
        QCOMPARE(contents(output), resultText); QCOMPARE(output->send(SCI_GETUNDOCURRENT), undo); QVERIFY(!action(window, "결과 저장")->isEnabled());
        // Failed recompare retains the old map, original documents and RESULT.
        QVERIFY(QFile::rename(r.file2_, r.file2_ + ".away")); action(window, "다시 비교")->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(!cancel->isEnabled(), 10000); left->verticalScrollBar()->setValue(50);
        QTRY_COMPARE(right->send(SCI_GETFIRSTVISIBLELINE), sptr_t(70)); QCOMPARE(contents(output), resultText);
        QVERIFY(QFile::rename(r.file2_ + ".away", r.file2_)); action(window, "전체 수동 완료")->trigger();
        action(window, "결과 저장")->trigger(); QTRY_COMPARE_WITH_TIMEOUT(window.ExitCode(), 0, 10000);
        QFile file(r.output_); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), resultText); window.close();
    }
    void workFileMenusRestoreAndUndo()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left.cpp");
        r.file2_ = dir.filePath("right.cpp"); r.output_ = dir.filePath("out.cpp");
        write(r.file1_, "head\na\nkeep\nz"); write(r.file2_, "head\nA\nkeep\nZ");
        CompareWindow window(r); window.show();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("RESULT"), 10000);
        auto* output = window.findChild<ScintillaEditBase*>("RESULT"); auto* tree = window.findChild<QTreeWidget*>("compareChanges");
        auto* status = window.findChild<QLabel*>("compareStatus"); auto* cancel = action(window, "취소"); auto* save = action(window, "결과 저장");
        auto* saveWork = action(window, "작업 저장..."); auto* loadWork = action(window, "작업 불러오기...");
        QVERIFY(saveWork && loadWork); QCOMPARE(saveWork->shortcut(), QKeySequence("Ctrl+Shift+S"));
        action(window, "블록 RIGHT")->trigger();
        const auto prefix = QString::fromUtf8("수동😀\r\n").toUtf8(); output->send(SCI_INSERTTEXT, 0, reinterpret_cast<sptr_t>(prefix.constData()));
        const auto text = contents(output); const auto before = output->send(SCI_GETUNDOCURRENT);
        const auto path = dir.filePath("session.hcmerge");
        chooseFile(saveWork, dir.filePath("session")); QTRY_VERIFY_WITH_TIMEOUT(!cancel->isEnabled(), 10000);
        QVERIFY2(QFile::exists(path), qPrintable(status->text() + " files: " + QDir(dir.path()).entryList(QDir::Files).join(',')));
        QVERIFY(!QFile::exists(r.output_)); QCOMPARE(window.ExitCode(), 3);
        QCOMPARE(output->send(SCI_GETUNDOCURRENT), before); QVERIFY(status->text().contains("작업 파일 저장 완료"));
        action(window, "왼쪽 전체 선택")->trigger(); save->trigger(); QTRY_COMPARE_WITH_TIMEOUT(window.ExitCode(), 0, 10000);
        chooseFile(loadWork, path); QTRY_VERIFY_WITH_TIMEOUT(!cancel->isEnabled(), 10000);
        QCOMPARE(contents(output), text); QCOMPARE(tree->topLevelItem(0)->text(3), QString("RIGHT"));
        QCOMPARE(tree->topLevelItem(1)->text(3), QString("미해결")); QVERIFY(!save->isEnabled()); QCOMPARE(window.ExitCode(), 3);
        output->send(SCI_UNDO); QCOMPARE(contents(output), QByteArray("head\na\nkeep\nz")); QCOMPARE(window.ExitCode(), 0);
        output->send(SCI_REDO); QCOMPARE(contents(output), text); QVERIFY(!save->isEnabled());
        auto* fileMenu = window.findChild<QMenuBar*>()->actions().front()->menu(); fileMenu->popup(window.mapToGlobal(QPoint(8, 48))); QTest::qWait(70);
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/work-light.png"));
        QVERIFY(fileMenu->grab().save(QCoreApplication::applicationDirPath() + "/work-menu-light.png")); fileMenu->hide();
        action(window, "Dark")->setChecked(true); QTest::qWait(70);
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/work-dark.png"));
        fileMenu->popup(window.mapToGlobal(QPoint(8, 48))); QTest::qWait(70);
        QVERIFY(fileMenu->grab().save(QCoreApplication::applicationDirPath() + "/work-menu-dark.png")); fileMenu->hide();
        // A malformed file, changed original, and stale checkpoint leave Undo and text intact.
        const auto position = output->send(SCI_GETUNDOCURRENT); const auto bad = dir.filePath("bad.hcmerge"); write(bad, "{broken");
        window.LoadWork(bad); QTRY_VERIFY_WITH_TIMEOUT(!cancel->isEnabled(), 10000);
        QCOMPARE(contents(output), text); QCOMPARE(output->send(SCI_GETUNDOCURRENT), position); QVERIFY(status->text().contains("처리 중단"));
        window.LoadWork(path); cancel->trigger(); QTRY_VERIFY_WITH_TIMEOUT(!cancel->isEnabled(), 10000);
        QVERIFY(status->text().contains("Canceled")); QCOMPARE(contents(output), text); QCOMPARE(output->send(SCI_GETUNDOCURRENT), position);
        write(r.file2_, "external input"); window.LoadWork(path); QTRY_VERIFY_WITH_TIMEOUT(!cancel->isEnabled(), 10000);
        QVERIFY(status->text().contains("InputChangedBeforeWorkLoad")); QCOMPARE(output->send(SCI_GETUNDOCURRENT), position);
        write(path, "external checkpoint"); window.SaveWork(path, true); QTRY_VERIFY_WITH_TIMEOUT(!cancel->isEnabled(), 10000);
        QVERIFY(status->text().contains("처리 중단")); QCOMPARE(contents(output), text); QCOMPARE(output->send(SCI_GETUNDOCURRENT), position);
        QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), QByteArray("external checkpoint"));
        output->send(SCI_UNDO); QCOMPARE(window.ExitCode(), 0); window.close();
    }
    void workReviewReopenAndOutputExpectation()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left"); r.file2_ = dir.filePath("right");
        r.base_ = dir.filePath("base"); r.output_ = dir.filePath("out");
        write(r.file1_, "base\n"); write(r.file2_, "base\n"); write(r.base_, "base\n"); const auto path = dir.filePath("review.hcmerge");
        {
            CompareWindow window(r); window.show(); QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("RESULT"), 10000);
            auto* output = window.findChild<ScintillaEditBase*>("RESULT"); auto* cancel = action(window, "취소");
            write(r.file2_, "new independent\n"); action(window, "다시 비교")->trigger(); QTRY_VERIFY_WITH_TIMEOUT(!cancel->isEnabled(), 10000);
            QVERIFY(!action(window, "결과 저장")->isEnabled()); window.SaveWork(path); QTRY_VERIFY_WITH_TIMEOUT(!cancel->isEnabled(), 10000);
            QVERIFY(QFile::exists(path)); QVERIFY(!QFile::exists(r.output_));
        }
        CompareWindow reopened(r); reopened.show(); QTRY_VERIFY_WITH_TIMEOUT(reopened.findChild<ScintillaEditBase*>("RESULT"), 10000);
        auto* output = reopened.findChild<ScintillaEditBase*>("RESULT"); auto* cancel = action(reopened, "취소"); auto* save = action(reopened, "결과 저장");
        QCOMPARE(contents(output), QByteArray("new independent\n")); reopened.LoadWork(path); QTRY_VERIFY_WITH_TIMEOUT(!cancel->isEnabled(), 10000);
        QCOMPARE(contents(output), QByteArray("base\n")); QVERIFY(!save->isEnabled());
        output->send(SCI_UNDO); QCOMPARE(contents(output), QByteArray("new independent\n")); QVERIFY(save->isEnabled());
        output->send(SCI_REDO); QVERIFY(!save->isEnabled()); action(reopened, "전체 수동 완료")->trigger(); QVERIFY(save->isEnabled());
        // Loading a checkpoint must not refresh the output revision captured when comparison began.
        write(r.output_, "external output"); save->trigger(); QTRY_VERIFY_WITH_TIMEOUT(!output->send(SCI_GETREADONLY), 10000);
        QCOMPARE(reopened.ExitCode(), 2); QFile file(r.output_); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), QByteArray("external output"));
    }
    void workControllerRestoresReviewAndSavepoint()
    {
        ScintillaEditBase editor; setText(editor, "left\n");
        auto plan = std::make_shared<MergePlan>(TwoWayPlan("left\n", "right\n", Diff("left\n", "right\n")));
        MergeController controller(&editor, plan, nullptr); controller.ChooseAll(Resolution::Left, "left\n"); controller.MarkSaved();
        auto states = controller.Model().State(); states[0] = {0, 0, Resolution::Manual, false};
        controller.RestoreWork("manual\r\n", states, true); QVERIFY(!controller.Saved()); QVERIFY(controller.Model().ReviewRequired());
        editor.send(SCI_UNDO); QCOMPARE(contents(&editor), QByteArray("left\n")); QVERIFY(controller.Saved());
        editor.send(SCI_REDO); QCOMPARE(controller.Model().State(), states); QVERIFY(controller.Model().ReviewRequired());
    }
    void twoWayLightDark()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("old.cpp"); r.file2_ = dir.filePath("new.cpp");
        write(r.file1_, "// original\nint add(int a, int b) {\n    return a + b;\n}\n");
        write(r.file2_, "// updated\nint add(int a, int b) {\n    return a + b + 1;\n}\n");
        CompareWindow window(r); window.show(); auto* tree = window.findChild<QTreeWidget*>("compareChanges");
        QTRY_VERIFY_WITH_TIMEOUT(tree->topLevelItemCount() > 0, 10000);
        QCOMPARE(window.findChildren<ScintillaEditBase*>().size(), qsizetype(2));
        for (auto* editor : window.findChildren<ScintillaEditBase*>()) { QVERIFY(editor->isVisible()); QVERIFY(editor->width() > 100); QVERIFY(editor->height() > 200); }
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/compare-light.png"));
        auto* dark = action(window, "Dark"); QVERIFY(dark); dark->setChecked(true); QTest::qWait(100);
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/compare-dark.png"));
        window.close();
    }
    // 오류 화면(Carbon 시안 er-20 · er-21): 비교 실패는 도구 모음 아래 알림 띠 — 한국어 제목 · 원인, 코드는 세부 정보에만,
    // 다음 행동(다른 파일 선택 · 다시 비교 · Hex로 비교 · 인코딩 선택)은 이미 있는 동작. 다시 비교는 실제로 다시 비교한다.
    void compareErrorScreens()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath(QString::fromUtf8("없는 파일.txt")); r.file2_ = dir.filePath("right.txt");
        write(r.file2_, "a\nb\n");
        CompareWindow window(r); window.show();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<fm::ui::ErrorPanel*>("compareError") && window.findChild<fm::ui::ErrorPanel*>("compareError")->isVisible(), 30000);
        auto* banner = window.findChild<fm::ui::ErrorPanel*>("compareError");
        QVERIFY2(banner->title().contains(QString::fromUtf8("없는 파일.txt")), qPrintable(banner->title()));
        QVERIFY(banner->title().contains(QString::fromUtf8("찾을 수 없어")));
        QVERIFY(!banner->title().contains("Could not")); QVERIFY(!banner->description().contains("win32:"));
        QVERIFY2(banner->detailsSummary().contains("win32:"), qPrintable(banner->detailsSummary()));
        QVERIFY(banner->detailsText().contains(QDir::toNativeSeparators(r.file1_)));
        QVERIFY(banner->action("open") && banner->action("again"));
        QCOMPARE(banner->action("open")->role(), fm::ui::Button::Primary);
        auto* status = window.findChild<QLabel*>("compareStatus");
        QVERIFY2(status->text().contains(QString::fromUtf8("비교하지 않음 · FILE 1")), qPrintable(status->text()));
        // 도구 모음 바로 아래(가운데 영역 맨 위)에 폭 전체 — 분할 칸으로 끼어들지 않는다.
        QCOMPARE(banner->parentWidget(), static_cast<QWidget*>(&window));
        QCOMPARE(banner->geometry().topLeft(), window.centralWidget()->mapTo(&window, QPoint()));
        QCOMPARE(banner->width(), window.centralWidget()->width());
        // FILE 머리 줄(시안 er-20): 실패한 쪽은 오류색 '찾을 수 없음', 다른 쪽은 형식 · 크기. 띠 아래에서 시작한다.
        auto* header1 = window.findChild<QWidget*>("compareFailureHeader_1"); auto* header2 = window.findChild<QWidget*>("compareFailureHeader_2");
        QVERIFY(header1 && header2); QTRY_VERIFY(header1->isVisible() && header2->isVisible());
        auto* format1 = window.findChild<QLabel*>("compareFailureFormat_1"); auto* format2 = window.findChild<QLabel*>("compareFailureFormat_2");
        QVERIFY2(format1->text().contains(QString::fromUtf8("찾을 수 없음")), qPrintable(format1->text()));
        QVERIFY(!format2->text().contains(QString::fromUtf8("찾을 수 없음"))); QVERIFY2(format2->text().contains("TXT"), qPrintable(format2->text()));
        QTRY_VERIFY(format1->mapTo(&window, QPoint()).y() > banner->geometry().bottom());
        // 칸 나눔은 정상 비교와 같은 1:1, 머리 줄 글꼴도 정상 비교 머리 줄(앱 UI 글꼴)과 같다.
        QTRY_VERIFY2(std::abs(header1->width() - header2->width()) <= 8, qPrintable(QString("%1 : %2").arg(header1->width()).arg(header2->width())));
        QCOMPARE(format1->font(), format2->font()); QCOMPARE(format1->font().pointSizeF(), QApplication::font().pointSizeF());
        // 파일이 생긴 뒤 띠의 '다시 비교'는 실제로 다시 비교하고 띠를 걷는다.
        write(r.file1_, "a\nc\n");
        banner->action("again")->click();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("FILE 1") && !banner->isVisible(), 30000);
        QVERIFY(!status->text().contains(QString::fromUtf8("비교하지 않음")));
        QVERIFY(!window.findChild<QWidget*>("compareFailureHeader_1"));
        // 해석 실패(FILE 1 을 CP949 로 고정): 제목 · 원인은 한국어, 코드는 세부 정보, Hex로 비교 · 인코딩 선택 · 다시 비교.
        write(r.file1_, QByteArray("A\xb0", 2));
        window.findChild<QAction*>("encoding1_CP949")->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(banner->isVisible(), 30000);
        QVERIFY2(banner->detailsSummary().contains("document-decode-invalid-cp949"), qPrintable(banner->detailsSummary()));
        QVERIFY(!banner->title().contains("document-")); QVERIFY(!banner->description().contains("document-"));
        QVERIFY(banner->action("hex") && banner->action("encoding") && banner->action("again"));
        QVERIFY2(status->text().contains(QString::fromUtf8("FILE 1을 읽을 수 없음")), qPrintable(status->text()));
        QVERIFY2(window.findChild<QLabel*>("compareFailureFormat_1")->text().contains(QString::fromUtf8("읽기 실패")), qPrintable(window.findChild<QLabel*>("compareFailureFormat_1")->text()));
        // 세부 정보는 접혀 있고, 펼치면 복사할 수 있다.
        QVERIFY(!banner->isDetailsExpanded()); banner->setDetailsExpanded(true);
        QTRY_VERIFY(banner->findChild<QWidget*>("errorCopy")->isVisible());
        window.close();
    }
    void recomparePreservesManualUndoAndFailure()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left.cpp");
        r.file2_ = dir.filePath("right.cpp"); r.output_ = dir.filePath("out.cpp");
        write(r.file1_, "left\n"); write(r.file2_, "right\n");
        CompareWindow window(r); window.show();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("RESULT"), 10000);
        auto* output = window.findChild<ScintillaEditBase*>("RESULT");
        auto* status = window.findChild<QLabel*>("compareStatus"); auto* retry = action(window, "다시 비교");
        auto* cancel = action(window, "취소"); auto* save = action(window, "결과 저장");
        action(window, "블록 RIGHT")->trigger();
        output->send(SCI_INSERTTEXT, 0, reinterpret_cast<sptr_t>("manual\n"));
        const auto text = contents(output); const auto undo = output->send(SCI_GETUNDOCURRENT);
        retry->trigger(); QTRY_VERIFY_WITH_TIMEOUT(!cancel->isEnabled(), 10000);
        QCOMPARE(window.findChild<ScintillaEditBase*>("RESULT"), output); QCOMPARE(contents(output), text);
        QCOMPARE(output->send(SCI_GETUNDOCURRENT), undo); QVERIFY(status->text().contains("입력 내용 동일"));
        output->send(SCI_UNDO); QCOMPARE(contents(output), QByteArray("right\n")); QVERIFY(save->isEnabled());
        output->send(SCI_REDO); QCOMPARE(contents(output), text); QVERIFY(!save->isEnabled());
        QVERIFY(QFile::rename(r.file2_, r.file2_ + ".away"));
        retry->trigger(); QTRY_VERIFY_WITH_TIMEOUT(!cancel->isEnabled(), 10000);
        QCOMPARE(contents(output), text); QCOMPARE(output->send(SCI_GETUNDOCURRENT), undo);
        QVERIFY(status->text().contains("재비교 중단")); QVERIFY(!output->send(SCI_GETREADONLY));
        QVERIFY(QFile::rename(r.file2_ + ".away", r.file2_));
        retry->trigger(); cancel->trigger(); QTRY_VERIFY_WITH_TIMEOUT(!cancel->isEnabled(), 10000);
        QCOMPARE(contents(output), text); QCOMPARE(output->send(SCI_GETUNDOCURRENT), undo);
        action(window, "전체 수동 완료")->trigger(); save->trigger(); QTRY_COMPARE_WITH_TIMEOUT(window.ExitCode(), 0, 10000);
        retry->trigger(); QTRY_VERIFY_WITH_TIMEOUT(!cancel->isEnabled(), 10000);
        QCOMPARE(window.ExitCode(), 0); QCOMPARE(contents(output), text); window.close();
    }
    void recompareChangedInputsRequiresReview()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left.cpp");
        r.file2_ = dir.filePath("right.cpp"); r.output_ = dir.filePath("out.cpp");
        const auto middle = QByteArray("unchanged line\n").repeated(20);
        write(r.file1_, "a\n" + middle + "z\n"); write(r.file2_, "A\n" + middle + "Z\n");
        CompareWindow window(r); window.show(); auto* tree = window.findChild<QTreeWidget*>("compareChanges");
        QTRY_COMPARE_WITH_TIMEOUT(tree->topLevelItemCount(), 2, 10000);
        action(window, "오른쪽 전체 선택")->trigger();
        auto* output = window.findChild<ScintillaEditBase*>("RESULT"); const auto text = contents(output);
        write(r.file1_, "a\n" + middle + "new tail\n");
        action(window, "다시 비교")->trigger(); QTRY_VERIFY_WITH_TIMEOUT(!action(window, "취소")->isEnabled(), 10000);
        QCOMPARE(contents(output), text); QCOMPARE(tree->topLevelItem(0)->text(3), QString("RIGHT"));
        QVERIFY(tree->topLevelItem(1)->text(3).contains("위치 재검토"));
        QCOMPARE(contents(window.findChild<ScintillaEditBase*>("LEFT")), QByteArray("a\n" + middle + "new tail\n"));
        auto* save = action(window, "결과 저장"); QVERIFY(!save->isEnabled());
        tree->setCurrentItem(tree->topLevelItem(1)); QVERIFY(!action(window, "블록 RIGHT")->isEnabled());
        QTest::qWait(60);
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/recompare-review.png"));
        // Old generation's native text Undo is usable but cannot resurrect trusted decisions.
        output->send(SCI_UNDO); QVERIFY(!save->isEnabled());
        output->send(SCI_REDO); QCOMPARE(contents(output), text); QVERIFY(!save->isEnabled());
        action(window, "전체 수동 완료")->trigger(); QVERIFY(save->isEnabled());
        output->send(SCI_UNDO); QVERIFY(!save->isEnabled()); output->send(SCI_REDO); QVERIFY(save->isEnabled());
        save->trigger(); QTRY_COMPARE_WITH_TIMEOUT(window.ExitCode(), 0, 10000);
        QFile file(r.output_); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), text); window.close();
    }
    void recompareWithoutConflictStillRequiresReview()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left.cpp");
        r.file2_ = dir.filePath("right.cpp"); r.base_ = dir.filePath("base.cpp"); r.output_ = dir.filePath("out.cpp");
        write(r.file1_, "base\n"); write(r.file2_, "base\n"); write(r.base_, "base\n");
        CompareWindow window(r); window.show();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<ScintillaEditBase*>("RESULT"), 10000);
        auto* output = window.findChild<ScintillaEditBase*>("RESULT"); auto* save = action(window, "결과 저장");
        write(r.file2_, "new independent change\n"); action(window, "다시 비교")->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(!action(window, "취소")->isEnabled(), 10000);
        QCOMPARE(contents(output), QByteArray("base\n"));
        QCOMPARE(window.findChild<QTreeWidget*>("compareChanges")->topLevelItemCount(), 1); QVERIFY(!save->isEnabled());
        action(window, "오른쪽 전체 선택")->trigger(); QCOMPARE(contents(output), QByteArray("new independent change\n"));
        output->send(SCI_UNDO); QVERIFY(!save->isEnabled()); output->send(SCI_REDO); QVERIFY(save->isEnabled());
        save->trigger(); QTRY_COMPARE_WITH_TIMEOUT(window.ExitCode(), 0, 10000); window.close();
    }
    void emptyRightMergeAndSave()
    {
        QTemporaryDir dir; Request r; r.file1_ = dir.filePath("left.cpp"); r.file2_ = dir.filePath("right.cpp");
        r.output_ = dir.filePath("result.cpp"); r.mode_ = "merge"; r.takeAll_ = "right";
        write(r.file1_, "left\n"); write(r.file2_, {});
        CompareWindow window(r); window.show();
        QTRY_COMPARE_WITH_TIMEOUT(window.findChildren<ScintillaEditBase*>().size(), qsizetype(3), 10000);
        auto* output = window.findChild<ScintillaEditBase*>("RESULT"); QVERIFY(output); QCOMPARE(output->send(SCI_GETLENGTH), sptr_t(0));
        auto* choose = action(window, QString::fromUtf8("왼쪽 전체 선택")); QVERIFY(choose); choose->trigger();
        auto* save = action(window, QString::fromUtf8("결과 저장")); QVERIFY(save); save->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(window.ExitCode(), 0, 10000);
        QFile file(r.output_); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), QByteArray("left\n"));
        window.close();
    }
    void nativeUndoRestoresDecisions()
    {
        const std::string left = "a\nkeep\nz\n", right = "A\nextra\nkeep\nZ\n";
        ScintillaEditBase editor; setText(editor, left);
        auto plan = std::make_shared<MergePlan>(TwoWayPlan(left, right, Diff(left, right)));
        MergeController controller(&editor, plan, nullptr);
        const auto initial = controller.Model().State();
        controller.Choose(1, controller.Model().Revision(), Resolution::Right);
        const auto chosen = controller.Model().State(); QCOMPARE(controller.Model().UnresolvedCount(), std::size_t(1));
        QCOMPARE(contents(&editor), QByteArray("A\nextra\nkeep\nz\n"));
        editor.send(SCI_UNDO); QCOMPARE(contents(&editor), QByteArray::fromStdString(left)); QCOMPARE(controller.Model().State(), initial);
        editor.send(SCI_REDO); QCOMPARE(controller.Model().State(), chosen);
        editor.send(SCI_INSERTTEXT, 1, reinterpret_cast<sptr_t>("manual"));
        QCOMPARE(controller.Model().UnresolvedCount(), std::size_t(2));
        editor.send(SCI_UNDO); QCOMPARE(controller.Model().State(), chosen);
        editor.send(SCI_REDO); QCOMPARE(controller.Model().UnresolvedCount(), std::size_t(2));
        controller.Choose(1, controller.Model().Revision(), Resolution::Manual);
        controller.Choose(2, controller.Model().Revision(), Resolution::Left);
        controller.MarkSaved(); QVERIFY(controller.Saved());
        editor.send(SCI_UNDO); QCOMPARE(controller.Model().UnresolvedCount(), std::size_t(1)); QVERIFY(!controller.Saved());
        editor.send(SCI_REDO); QVERIFY(controller.Saved());
        editor.send(SCI_UNDO); editor.send(SCI_UNDO);
        QCOMPARE(controller.Model().UnresolvedCount(), std::size_t(2));
        // Branching after Undo must discard the old decision states as well as native Redo.
        controller.ChooseAll(Resolution::Left, QByteArray::fromStdString(left)); QVERIFY(!editor.send(SCI_CANREDO));
        editor.send(SCI_UNDO); QCOMPARE(controller.Model().UnresolvedCount(), std::size_t(2));
        editor.send(SCI_REDO); QCOMPARE(controller.Model().UnresolvedCount(), std::size_t(0));
    }
    void manualCrossBoundaryAndUtf8()
    {
        const auto left = QString::fromUtf8("가\r\n유지\r\n끝").toUtf8().toStdString();
        const auto right = QString::fromUtf8("나\r\n추가\r\n유지\r\n마침").toUtf8().toStdString();
        ScintillaEditBase editor; setText(editor, left);
        MergeController controller(&editor, std::make_shared<MergePlan>(TwoWayPlan(left, right, Diff(left, right))), nullptr);
        controller.Choose(1, controller.Model().Revision(), Resolution::Right);
        const auto before = controller.Model().State(); const auto text = contents(&editor);
        // Remove across both block boundaries; no remaining block may overwrite ambiguous text.
        editor.send(SCI_SETTARGETSTART, 3); editor.send(SCI_SETTARGETEND, uptr_t(editor.send(SCI_GETLENGTH)));
        editor.send(SCI_REPLACETARGET, 0, reinterpret_cast<sptr_t>(""));
        QVERIFY(!controller.Model().State()[0].mapped_); QVERIFY(!controller.Model().State()[1].mapped_);
        QVERIFY_EXCEPTION_THROWN(controller.Choose(1, controller.Model().Revision(), Resolution::Right), Failure);
        editor.send(SCI_UNDO); QCOMPARE(contents(&editor), text); QCOMPARE(controller.Model().State(), before);
        controller.Choose(2, controller.Model().Revision(), Resolution::Right);
        QCOMPARE(contents(&editor), QByteArray::fromStdString(right));
    }
    void twoWayBlockWindow()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left.cpp");
        r.file2_ = dir.filePath("right.cpp"); r.output_ = dir.filePath("out.cpp");
        write(r.file1_, "a\nkeep\nz\n"); write(r.file2_, "A\nextra\nkeep\nZ\n");
        CompareWindow window(r); window.show(); auto* tree = window.findChild<QTreeWidget*>("compareChanges");
        QTRY_COMPARE_WITH_TIMEOUT(tree->topLevelItemCount(), 2, 10000);
        auto* output = window.findChild<ScintillaEditBase*>("RESULT"); QVERIFY(output);
        auto* save = action(window, QString::fromUtf8("결과 저장")); QVERIFY(save); QVERIFY(!save->isEnabled());
        action(window, QString::fromUtf8("블록 RIGHT"))->trigger();
        tree->setCurrentItem(tree->topLevelItem(1)); action(window, QString::fromUtf8("블록 LEFT"))->trigger();
        QCOMPARE(contents(output), QByteArray("A\nextra\nkeep\nz\n")); QVERIFY(save->isEnabled()); save->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(window.ExitCode(), 0, 10000);
        output->setFocus(); QTest::keyClick(output, Qt::Key_Z, Qt::ControlModifier);
        QTRY_VERIFY(!save->isEnabled()); QCOMPARE(window.ExitCode(), 3);
        output->send(SCI_REDO); QVERIFY(save->isEnabled()); QCOMPARE(window.ExitCode(), 0);
        QFile file(r.output_); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), QByteArray("A\nextra\nkeep\nz\n"));
        window.close();
    }
    void emptyBlocksAndPrefixEdits()
    {
        const std::string left = "head\nkeep\nend", right = "head\ninsert\nkeep\nEND";
        ScintillaEditBase editor; setText(editor, left);
        MergeController controller(&editor, std::make_shared<MergePlan>(TwoWayPlan(left, right, Diff(left, right))), nullptr);
        const auto initial = controller.Model().State();
        QCOMPARE(initial[0].begin_, initial[0].end_);
        editor.send(SCI_INSERTTEXT, 0, reinterpret_cast<sptr_t>("prefix\n"));
        QCOMPARE(controller.Model().State()[0].begin_, initial[0].begin_ + 7);
        controller.Choose(1, controller.Model().Revision(), Resolution::Right);
        controller.Choose(2, controller.Model().Revision(), Resolution::Right);
        QCOMPARE(contents(&editor), QByteArray("prefix\nhead\ninsert\nkeep\nEND"));
        controller.Choose(1, controller.Model().Revision(), Resolution::Left);
        QCOMPARE(contents(&editor), QByteArray("prefix\nhead\nkeep\nEND"));
        editor.send(SCI_UNDO); editor.send(SCI_UNDO); editor.send(SCI_UNDO); editor.send(SCI_UNDO);
        QCOMPARE(contents(&editor), QByteArray::fromStdString(left)); QCOMPARE(controller.Model().State(), initial);
        // Joining both sides at an empty BASE must preserve missing final newlines.
        const auto merged = Merge("", "left", "right");
        ScintillaEditBase gap; setText(gap, "");
        MergeController gapController(&gap, std::make_shared<MergePlan>(ThreeWayPlan("", "left", "right", merged)), nullptr);
        gapController.Choose(1, gapController.Model().Revision(), Resolution::RightThenLeft);
        QCOMPARE(contents(&gap), QByteArray("rightleft")); gap.send(SCI_UNDO);
        QCOMPARE(contents(&gap), QByteArray{}); QCOMPARE(gapController.Model().UnresolvedCount(), std::size_t(1));
    }
    void boundedDecisionHistory()
    {
        const std::string left = "old\n", right = "new\n";
        ScintillaEditBase editor; setText(editor, left);
        MergeController controller(&editor, std::make_shared<MergePlan>(TwoWayPlan(left, right, Diff(left, right))), nullptr, 1);
        controller.Choose(1, controller.Model().Revision(), Resolution::Right);
        editor.send(SCI_UNDO); QCOMPARE(contents(&editor), QByteArray::fromStdString(left));
        QCOMPARE(controller.Model().UnresolvedCount(), std::size_t(1)); QVERIFY(!controller.Model().State()[0].mapped_);
        QVERIFY_EXCEPTION_THROWN(controller.Choose(1, controller.Model().Revision(), Resolution::Right), Failure);
        controller.ChooseAll(Resolution::Manual); QCOMPARE(contents(&editor), QByteArray::fromStdString(left));
        QCOMPARE(controller.Model().UnresolvedCount(), std::size_t(0));
    }
    void threeWayBlockWindow()
    {
        QTemporaryDir dir; Request r; r.mode_ = "merge"; r.file1_ = dir.filePath("left.cpp");
        r.file2_ = dir.filePath("right.cpp"); r.base_ = dir.filePath("base.cpp"); r.output_ = dir.filePath("out.cpp");
        write(r.base_, "head\nbase1\nmiddle\nbase2\nend\n"); write(r.file1_, "head\nleft1\nmiddle\nleft2\nend\n");
        write(r.file2_, "head\nright1\nmiddle\nright2\nend\n");
        CompareWindow window(r); window.show(); auto* tree = window.findChild<QTreeWidget*>("compareChanges");
        QTRY_COMPARE_WITH_TIMEOUT(tree->topLevelItemCount(), 2, 10000);
        action(window, "LEFT → RIGHT")->trigger();
        tree->setCurrentItem(tree->topLevelItem(1)); action(window, QString::fromUtf8("블록 BASE"))->trigger();
        auto* output = window.findChild<ScintillaEditBase*>("RESULT"); QVERIFY(output);
        QCOMPARE(contents(output), QByteArray("head\nleft1\nright1\nmiddle\nbase2\nend\n"));
        auto* save = action(window, QString::fromUtf8("결과 저장")); QVERIFY(save->isEnabled());
        output->send(SCI_UNDO); QVERIFY(!save->isEnabled()); output->send(SCI_REDO); QVERIFY(save->isEnabled());
        auto* dark = action(window, "Dark"); dark->setChecked(false); QTest::qWait(60);
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/merge-blocks-light.png"));
        dark->setChecked(true); QTest::qWait(60);
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath() + "/merge-blocks-dark.png"));
        save->trigger(); QTRY_COMPARE_WITH_TIMEOUT(window.ExitCode(), 0, 10000); window.close();
    }
};
int main(int Argc, char** Argv)
{
    QApplication App(Argc, Argv);
    // The standard local UI harness probes native DPI before applying a target DPR.
    if (App.arguments().contains("--probe-dpr"))
    {
        std::printf("%.12g", App.primaryScreen()->devicePixelRatio()); return 0;
    }
    CompareUiTests Tests; return QTest::qExec(&Tests, Argc, Argv);
}
#include "tstCompareUi.moc"
