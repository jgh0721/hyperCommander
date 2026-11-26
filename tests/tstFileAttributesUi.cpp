#include "stdafx.h"
#include "HyperCommander/UIs/fileAttributesDialog.hpp"
#include "UniqueLibs/qtPathRow.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include <QtTest>
#include <QTemporaryDir>
#include <QFile>
#include <QPushButton>
#include <fmwidgets/Button.h>
#include <fmstyle/ThemeManager.h>
#include <QScrollArea>
#include <QScrollBar>

class AttributeUiTests : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase()
    {
        auto& Theme = fm::style::ThemeManager::instance();
        Theme.setScheme(qEnvironmentVariable("HC_ATTRIBUTE_DARK").isEmpty() ? fm::style::ThemeManager::Scheme::Light : fm::style::ThemeManager::Scheme::Dark);
        Theme.install(*qobject_cast<QApplication*>(QApplication::instance()));
        const auto Points=qEnvironmentVariableIntValue("HC_ATTRIBUTE_FONT_PT");
        if(Points>0) { auto Font=qApp->font(); Font.setPointSize(Points); qApp->setFont(Font); }
    }
    void previewApplyAndRecursiveInvalidation_data()
    {
        QTest::addColumn<bool>("Expanded");
        QTest::newRow("keep-collapsed") << false;
        QTest::newRow("keep-expanded") << true;
    }
    void previewApplyAndRecursiveInvalidation()
    {
        QFETCH(bool, Expanded);
        QTemporaryDir Root; QVERIFY(Root.isValid());
        const auto FolderName = QStringLiteral("Television.Release.Final.Folder");
        const auto FolderPath = Root.filePath(QString(80, 'W') + '/' + FolderName);
        const auto FilePath = FolderPath + "/item.txt";
        QVERIFY(QDir().mkpath(FolderPath));
        QFile File(FilePath); QVERIFY(File.open(QIODevice::WriteOnly)); File.write("unchanged"); File.close();
        const auto Reader = hc::storage::MakeNativeReadProvider(hc::storage::LocatorKind::Local);
        const hc::storage::Locator At{hc::storage::LocatorKind::Local, QDir::toNativeSeparators(FolderPath).toStdString()};
        const auto Entry = Reader->Resolve(At, {}).get(); QVERIFY(Entry.HasValue());
        hc::ui::FileAttributesDialog Dialog({Entry.Value()}, Reader, {}); Dialog.show();
        auto* Value = Dialog.findChild<QComboBox*>("hc.attributes.value1"); QVERIFY(Value);
        auto* Recursive = Dialog.findChild<QCheckBox*>("hc.attributes.recursive"); QVERIFY(Recursive);
        QTRY_VERIFY_WITH_TIMEOUT(Recursive->isEnabled(), 5000);
        QVERIFY(!Dialog.AcceptButton()->isEnabled()); Value->setCurrentIndex(1);
        QTRY_VERIFY(Dialog.AcceptButton()->isEnabled());
        Recursive->setChecked(true); QCOMPARE(Dialog.AcceptButton()->text(), QString::fromUtf8("대상 확인"));
        QTest::mouseClick(Dialog.AcceptButton(), Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(Dialog.AcceptButton()->text(), QString::fromUtf8("적용"), 5000);
        auto* Details = Dialog.findChild<QPlainTextEdit*>("hc.attributes.details"); QVERIFY(Details->toPlainText().contains("item.txt"));
        auto* TargetPath = static_cast<hc::ui::PathRow*>(Dialog.findChild<QWidget*>("hc.attributes.targetPath")); QVERIFY(TargetPath);
        QCOMPARE(TargetPath->toolTip(), QDir::toNativeSeparators(FolderPath));
        QCOMPARE(TargetPath->NameLabel()->text(), FolderName);
        QTRY_VERIFY(TargetPath->NameLabel()->width() >= TargetPath->NameLabel()->fontMetrics().horizontalAdvance(FolderName));
        QVERIFY(TargetPath->PathLabel()->width() < TargetPath->PathLabel()->fontMetrics().horizontalAdvance(TargetPath->PathLabel()->text()));
        QVERIFY(TargetPath->mapTo(&Dialog, QPoint()).y() < Recursive->mapTo(&Dialog, QPoint()).y());
        QVERIFY(!Details->isVisible());
        auto* ShowDetails = Dialog.findChild<QPushButton*>("hc.attributes.showDetails"); QVERIFY(ShowDetails);
        QTest::mouseClick(ShowDetails, Qt::LeftButton); QVERIFY(Details->isVisible());
        QTest::mouseClick(ShowDetails, Qt::LeftButton); QVERIFY(!Details->isVisible());
        auto* Scroll=Dialog.findChild<QScrollArea*>(); QVERIFY(Scroll); QTRY_COMPARE(Scroll->verticalScrollBar()->maximum(),0);
        const auto Shot = qEnvironmentVariable("HC_ATTRIBUTE_SHOT"); if (!Shot.isEmpty()) { QTest::qWait(100); QVERIFY(Dialog.grab().save(Shot)); }
        if (Expanded) QTest::mouseClick(ShowDetails, Qt::LeftButton);
        QTest::mouseClick(Dialog.AcceptButton(), Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(Dialog.AcceptButton()->text(), QString::fromUtf8("닫기"), 5000);
        QVERIFY(Dialog.Changed());
        QCOMPARE(ShowDetails->isChecked(), Expanded);
        QCOMPARE(Details->isVisible(), Expanded);
        if (!Expanded) QTest::mouseClick(ShowDetails, Qt::LeftButton);
        QVERIFY(Details->isVisible());
        QVERIFY(Details->toPlainText().contains(FilePath.split('/').last()));
        QVERIFY(GetFileAttributesW(FilePath.toStdWString().c_str()) & FILE_ATTRIBUTE_HIDDEN);
        QVERIFY(File.open(QIODevice::ReadOnly)); QCOMPARE(File.readAll(), QByteArray("unchanged")); File.close();
        SetFileAttributesW(FilePath.toStdWString().c_str(), FILE_ATTRIBUTE_NORMAL);
        SetFileAttributesW(FolderPath.toStdWString().c_str(), FILE_ATTRIBUTE_DIRECTORY);
    }
};
QTEST_MAIN(AttributeUiTests)
#include "tstFileAttributesUi.moc"
