#include "stdafx.h"
#include "tstRegistryEditors.hpp"

/// 모듈
/// UIs
#include "HyperCommander/UIs/registryEditors.hpp"
#include "HyperCommander/UIs/registryDraftNotice.hpp"
#include "HyperCommander/UIs/registryDetailLayout.hpp"
#include <fmwidgets/ContentStack.h>
#include <fmwidgets/ScrollPanel.h>
#include <fmwidgets/Label.h>
#include "UniqueLibs/productTheme.hpp"
#include <QDir>
#include "HyperCommander/UIs/registryPolicyEditor.hpp"
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/ui/pathListEditor.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
#include <fmwidgets/ValueInputs.h>
#include <fmwidgets/HexBufferEditor.h>
#include <fmwidgets/PathEntryDelegate.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/SegmentedControl.h>
#include <fmwidgets/ReorderList.h>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QTest>
#include <QFontInfo>
#include <QSignalSpy>
#include <QAbstractItemModelTester>
#include <QThread>

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY(lcRegistryEditorTests, "hc.tests.registryEditors")
using namespace hc::registry;
void RegistryEditorTests::policyOptions()
{
    RegistryPolicyEntry Entry; Entry.policy.key = "Software\\HyperCommanderTests\\Editor"; Entry.policy.scope = "User";
    const auto Node = AdmxCatalog::Parse(R"XML(<policy key="Software\HyperCommanderTests\Editor" valueName="On"><elements><decimal id="number" valueName="Number" required="true" minValue="2" maxValue="8"/><text id="text" valueName="Text" required="true"/><list id="list" key="Software\HyperCommanderTests\Editor\List" explicitValue="true"/></elements></policy>)XML");
    QVERIFY(Node); Entry.policy.definition = *Node; Entry.observation.state = PolicyState::Partial;
    Entry.observation.options = {{"number", "4"}, {"text", "before"}, {"list", QVariantList{QVariantMap{{"name", "a"}, {"data", "first"}}, QVariantMap{{"name", "b"}, {"data", "second"}}}}};
    RegistryPolicyEditor Editor; QVERIFY(Editor.SetPolicy(Entry)); QVERIFY(!Editor.IsModified());
    auto* State = Editor.findChild<fm::ui::SegmentedControl*>("hc.registry.policy.state"); QVERIFY(State);
    QCOMPARE(State->currentIndex(), -1); for (auto* Button : State->findChildren<QPushButton*>()) QVERIFY(!Button->isChecked());
    auto* Save = Editor.findChild<fm::ui::Button*>("hc.registry.policy.save"); QVERIFY(Save); QVERIFY(!Save->isEnabled());
    State->setCurrentIndex(1); QCOMPARE(Editor.State(), PolicyState::Enabled); QVERIFY(Editor.IsModified()); QVERIFY(Save->isEnabled());
    auto* Number = Editor.findChild<fm::ui::UnsignedNumberEdit*>("hc.policy.number"); QVERIFY(Number); Number->setDraft("9"); QVERIFY(!Save->isEnabled());
    Number->setDraft("8"); QVERIFY(Save->isEnabled());
    auto* Text = Editor.findChild<fm::ui::TextField*>("hc.policy.text"); QVERIFY(Text); Text->setText(""); QVERIFY(!Save->isEnabled()); Text->setText("after"); QVERIFY(Save->isEnabled());
    auto* List = Editor.findChild<fm::ui::ReorderListWidget*>("hc.policy.list"); QVERIFY(List); QVERIFY(List->MoveRow(0, 1));
    QCOMPARE(Editor.Options()["list"].toList()[0].toMap()["name"].toString(), QString("b"));
    QSignalSpy Saved(&Editor, &RegistryPolicyEditor::SaveRequested); Save->click(); QCOMPARE(Saved.count(), 1);
    RegistryPolicyEditor Restored;
    QVERIFY(Restored.RestoreInput(Entry, Editor.CaptureInput()));
    QCOMPARE(Restored.CaptureInput(), Editor.CaptureInput());
    Editor.SetBusy(true); QVERIFY(!Save->isEnabled()); Editor.Discard(); QVERIFY(Editor.IsModified()); QVERIFY(!Editor.SetPolicy(Entry));
    QSignalSpy Cancelled(&Editor, &RegistryPolicyEditor::CancelRequested);
    const auto Buttons = Editor.findChildren<fm::ui::Button*>();
    const auto Cancel = std::find_if(Buttons.cbegin(), Buttons.cend(), [](auto* Button) { return Button->text() == RegistryPolicyEditor::tr("취소"); });
    QVERIFY(Cancel != Buttons.cend()); QVERIFY((*Cancel)->isEnabled()); (*Cancel)->click(); QCOMPARE(Cancelled.count(), 1);
    QVERIFY(Editor.IsModified()); QCOMPARE(Editor.Options()["text"].toString(), QString("after"));
    Editor.SetBusy(false); Editor.Discard(); QVERIFY(!Editor.IsModified()); QCOMPARE(Editor.State(), PolicyState::Partial);
    Entry.observation.options["text"] = QString(1100, 'x');
    Entry.policy.presentation = *AdmxCatalog::Parse(R"XML(<presentation id="p"><text>Before field</text><comboBox refId="text"><label>Text choice</label><default>default choice</default><suggestion>second choice</suggestion><suggestion>first choice</suggestion></comboBox></presentation>)XML");
    QVERIFY(Editor.SetPolicy(Entry));
    QCOMPARE(Editor.Options()["text"].toString().size(), 1100);
    auto* Choices = Editor.findChild<fm::ui::ChoiceBox*>("hc.policy.choices.text"); QVERIFY(Choices);
    QCOMPARE(Choices->itemText(0), QString("first choice"));
    QCOMPARE(RegistryPolicyDefinition::Defaults(Entry.policy)["text"].toString(), QString("default choice"));
    Editor.findChild<fm::ui::SegmentedControl*>("hc.registry.policy.state")->setCurrentIndex(1);
    QVERIFY(!Save->isEnabled());
    Choices->setCurrentIndex(0); QVERIFY(Save->isEnabled()); QCOMPARE(Editor.Options()["text"].toString(), QString("first choice"));
    Editor.Discard();
    Entry.localError = ERROR_ACCESS_DENIED; QVERIFY(Editor.SetPolicy(Entry)); QVERIFY(!Editor.findChild<fm::ui::SegmentedControl*>("hc.registry.policy.state")->isEnabled());
}
void RegistryEditorTests::textDraftAndSave()
{
    RegistryValueEditor Editor;
    const RegistryValue Original{"Text", REG_SZ, RegistryValueCodec::EncodeText(REG_SZ, "before").value};
    QVERIFY(Editor.SetValue(Original)); QVERIFY(!Editor.IsModified());
    auto* Field = Editor.findChild<fm::ui::TextField*>("hc.registry.text"); QVERIFY(Field);
    Field->setText("after"); QVERIFY(Editor.IsModified()); QVERIFY(!Editor.SetValue(Original));
    QCOMPARE(RegistryValueCodec::DecodeText(Editor.Draft().value).text, QString("after"));
    bool Saved = false;
    connect(&Editor, &RegistryValueEditor::SaveRequested, &Editor, [&](const RegistryValue& Before, const RegistryValue& After) {
        QVERIFY(Before == Original); QCOMPARE(RegistryValueCodec::DecodeText(After).text, QString("after")); Saved = true;
    });
    Editor.findChild<fm::ui::Button*>("hc.registry.save")->click(); QVERIFY(Saved);
    Editor.SetBusy(true); Editor.Discard(); QVERIFY(Editor.IsModified());
    Editor.SetBusy(false); Editor.Discard(); QVERIFY(!Editor.IsModified()); QVERIFY(Editor.Draft().value == Original);
    Field->setText("saved"); const auto Draft = Editor.Draft().value;
    Editor.AcceptSaved(Draft); QVERIFY(!Editor.IsModified()); QVERIFY(Editor.Draft().value == Draft);
    QVERIFY(Editor.SetValue({"Multi", REG_MULTI_SZ, RegistryValueCodec::EncodeText(REG_MULTI_SZ, "one\ntwo").value}));
    auto* Multi = Editor.findChild<fm::ui::MultilineField*>(); QVERIFY(Multi); Multi->setPlainText("one\n\nthree");
    QCOMPARE(RegistryValueCodec::DecodeText(Editor.Draft().value).text, QString("one\nthree"));
}
void RegistryEditorTests::malformedPreservation()
{
    RegistryValueEditor Editor;
    for (const auto& Value : QList<RegistryValue>{{"Bad", REG_SZ, QByteArray::fromHex("00d80000")},
            {"MissingNul", REG_EXPAND_SZ, QByteArray::fromHex("4100")},
            {"Short", REG_DWORD, "123"}, {"Unknown", 0xf00, QByteArray::fromHex("ff0000")}}) {
        QVERIFY(Editor.SetValue(Value)); QVERIFY(!Editor.IsModified()); QVERIFY(Editor.Draft().value == Value);
        auto* Hex = Editor.findChild<fm::ui::HexBufferEditor*>(); QVERIFY(Hex); QCOMPARE(Hex->data(), Value.bytes);
        Hex->setSelection(0, 1); QVERIFY(Hex->replaceSelection(QByteArray::fromHex("42"))); QVERIFY(Editor.IsModified());
        Editor.Discard(); QVERIFY(Editor.Draft().value == Value);
    }
}
void RegistryEditorTests::numbersAndBinary()
{
    RegistryValueEditor Editor;
    const RegistryValue Value{"Number", REG_QWORD, RegistryValueCodec::EncodeNumber(REG_QWORD, Q_UINT64_C(0xffffffffffffffff)).value};
    QVERIFY(Editor.SetValue(Value)); auto* Number = Editor.findChild<fm::ui::UnsignedNumberEdit*>(); QVERIFY(Number);
    QVERIFY(Number->setRadix(10)); QVERIFY(!Editor.IsModified());
    Number->setDraft("18446744073709551616"); QVERIFY(Editor.IsModified()); QVERIFY(!Editor.Draft());
    QVERIFY(!Editor.findChild<fm::ui::Button*>("hc.registry.save")->isEnabled()); Editor.Discard();
    QVERIFY(Editor.SetValue({"Binary", REG_BINARY, QByteArray::fromHex("010203")}));
    auto* Hex = Editor.findChild<fm::ui::HexBufferEditor*>(); Hex->setSelection(1, 1);
    QVERIFY(Hex->replaceSelection(QByteArray::fromHex("aa"))); QCOMPARE(Editor.Draft().value.bytes, QByteArray::fromHex("01aa03"));
    Hex->undo(); QVERIFY(!Editor.IsModified()); Hex->redo(); QVERIFY(Editor.IsModified());
}
void RegistryEditorTests::pathsAndCancellation()
{
    hc::ui::PathEntryModel Model; QAbstractItemModelTester Tester(&Model, QAbstractItemModelTester::FailureReportingMode::QtTest);
    QVERIFY(Model.SetValue("A;;%ROOT%;A;")); QCOMPARE(Model.rowCount(), 5); QCOMPARE(Model.Value(), QString("A;;%ROOT%;A;"));
    QVERIFY(Model.moveRows({}, 2, 1, {}, 0)); QCOMPARE(Model.Value(), QString("%ROOT%;A;;A;"));
    QVERIFY(Model.Remove(2)); QVERIFY(Model.Insert(1, "B")); QCOMPARE(Model.Value(), QString("%ROOT%;B;A;A;"));
    QVERIFY(!Model.SetValue(QString(QChar(0)))); QCOMPARE(Model.rowCount(), 5);
    Model.SetResolver([](const QString& Raw) {
        QThread::msleep(5); return hc::ui::PathResolution{Raw + "-old", hc::ui::PathResolution::Status::Missing, {}};
    });
    QTest::qWait(170);
    Model.SetResolver([](const QString& Raw) { return hc::ui::PathResolution{Raw + "-new", hc::ui::PathResolution::Status::Exists, {}}; });
    QVERIFY(Model.SetValue("latest"));
    QTRY_COMPARE(Model.index(0).data(fm::ui::PathEntryDelegate::ExpandedPathRole).toString(), QString("latest-new"));
    Model.SetResolver([](const QString&) -> hc::ui::PathResolution { throw 1; });
    QTRY_COMPARE(Model.index(0).data(fm::ui::PathEntryDelegate::PathStatusRole).toInt(), int(hc::ui::PathResolution::Status::Unresolved));
    hc::ui::PathListEditor Editor; QVERIFY(Editor.SetValue("A;;B;")); QVERIFY(!Editor.IsModified());
    QVERIFY(Editor.Model()->moveRows({}, 2, 1, {}, 0)); QVERIFY(Editor.IsModified()); QCOMPARE(Editor.Value(), QString("B;A;;"));
    auto* Toggle = Editor.findChild<fm::ui::Button*>("hc.pathList.textMode"); QVERIFY(Toggle); Toggle->click();
    auto* Raw = Editor.findChild<fm::ui::TextField*>("hc.pathList.raw"); QVERIFY(Raw); QCOMPARE(Raw->text(), Editor.Value());
    Raw->setText("X;;Y;"); QCOMPARE(Editor.Value(), QString("X;;Y;")); Toggle->click(); QCOMPARE(Editor.Model()->Value(), QString("X;;Y;"));
    Editor.SetResolver([](const QString& Entry) { return hc::ui::PathResolution{Entry, Entry == "X" ? hc::ui::PathResolution::Status::Missing : hc::ui::PathResolution::Status::Unresolved, {}}; });
    QTRY_COMPARE(Editor.Model()->index(0).data(fm::ui::PathEntryDelegate::PathStatusRole).toInt(), int(hc::ui::PathResolution::Status::Missing));
    Editor.findChild<fm::ui::Button*>("hc.pathList.clean")->click(); QCOMPARE(Editor.Value(), QString(";Y;"));
}
void RegistryEditorTests::restoreInput()
{
    for (const auto& Value : QList<RegistryValue>{
             {"Number", REG_DWORD, RegistryValueCodec::EncodeNumber(REG_DWORD, 1).value},
             {"String", REG_SZ, RegistryValueCodec::EncodeText(REG_SZ, "old").value},
             {"Multi", REG_MULTI_SZ, RegistryValueCodec::EncodeText(REG_MULTI_SZ, "one\ntwo").value},
             {"Binary", REG_BINARY, QByteArray::fromHex("123456")}}) {
        RegistryValueEditor Original;
        QVERIFY(Original.SetValue(Value));
        if (Value.type == REG_DWORD) {
            auto* Number = Original.findChild<fm::ui::UnsignedNumberEdit*>();
            QVERIFY(Number->setRadix(10)); Number->setDraft("00512"); Number->editor()->setCursorPosition(3);
        } else if (Value.type == REG_BINARY) {
            auto* Hex = Original.findChild<fm::ui::HexBufferEditor*>();
            Hex->setSelection(1, 1); QVERIFY(Hex->replaceSelection("x")); Hex->setInsertMode(true); Hex->setCursorOffset(1);
        } else if (Value.type == REG_MULTI_SZ) {
            auto* Multi = Original.findChild<fm::ui::MultilineField*>(); Multi->setPlainText("abc\n\nxyz");
            auto Cursor = Multi->textCursor(); Cursor.setPosition(2); Multi->setTextCursor(Cursor);
        } else {
            auto* Text = Original.findChild<fm::ui::TextField*>("hc.registry.text"); Text->setText("new"); Text->setCursorPosition(1);
        }
        QVERIFY(Original.IsModified());
        const auto Input = Original.CaptureInput();
        RegistryValueEditor Restored;
        QSignalSpy Saved(&Restored, &RegistryValueEditor::SaveRequested);
        QVERIFY(Restored.RestoreInput(Input)); QCOMPARE(Restored.CaptureInput(), Input);
        QVERIFY(Restored.Draft().value == Original.Draft().value); QCOMPARE(Saved.size(), 0);
        Restored.Rebase({"Changed", REG_BINARY, "other"});
        Restored.Discard(); QCOMPARE(Restored.Draft().value.bytes, QByteArray("other")); QCOMPARE(Saved.size(), 0);
    }
    RegistryValueEditor Invalid, Reopened;
    QVERIFY(Invalid.SetValue({"Incomplete", REG_DWORD, QByteArray(4, 0)}));
    Invalid.findChild<fm::ui::UnsignedNumberEdit*>()->setDraft("");
    QVERIFY(Reopened.RestoreInput(Invalid.CaptureInput())); QVERIFY(!Reopened.Draft());
    QVERIFY(!Reopened.findChild<fm::ui::Button*>("hc.registry.save")->isEnabled());
}
void RegistryEditorTests::draftNotices()
{
    auto& Theme = fm::style::ThemeManager::instance();
    Theme.setDesign(hc::theme::ProductDesign);
    Theme.setUiFontPx(15);
    Theme.install(*qApp);
    const QString Directory = qEnvironmentVariable("HC_DRAFT_SHOTS");
    for (bool Dark : {false, true}) {
        Theme.setScheme(Dark ? fm::style::ThemeManager::Scheme::Dark : fm::style::ThemeManager::Scheme::Light);
        QWidget Page;
        Page.resize(914, 350);
        hc::ui::DraftNotice Notice(&Page);
        Notice.resize(914, 58);
        Notice.Show(tr("저장하지 않은 변경을 되살렸습니다"), tr("12-27 18:42에 고치던 값입니다. 레지스트리의 값은 아직 0x00000001 (1)입니다."));
        Page.show();
        QCoreApplication::processEvents();
        if (!Directory.isEmpty()) QVERIFY(Notice.grab().save(QDir(Directory).filePath(Dark ? "DraftNoticeDark.png" : "DraftNotice.png")));
        bool Keep = false, Reset = false;
        Notice.resize(626, 274);
        Notice.Conflict("ToolDirs", "C:\\Tools", tr("지금 레지스트리"), "C:\\Tools;D:\\Bin", "C:\\Tools;C:\\Git\\cmd",
                        [&] { Keep = true; }, [&] { Reset = true; });
        QCoreApplication::processEvents();
        if (!Directory.isEmpty()) QVERIFY(Notice.grab().save(QDir(Directory).filePath(Dark ? "DraftConflictDark.png" : "DraftConflict.png")));
        auto* Table = Notice.findChild<QTableWidget*>();
        QVERIFY(Table && Table->rowCount() == 3);
        QCOMPARE(Table->item(2, 1)->text(), QString("C:\\Tools;C:\\Git\\cmd"));
        QVERIFY(!Keep && !Reset);
        Notice.findChild<QPushButton*>("hc.workspace.keep")->click(); QVERIFY(Keep && !Reset);
        Notice.Unreadable(1, [&] { Reset = true; });
        QVERIFY(!Reset); Notice.findChild<QPushButton*>("hc.workspace.delete")->click(); QVERIFY(Reset);
        hc::workspace::Draft Item;
        Item.title_ = "Synthetic"; Item.touched_ = QDateTime::currentDateTimeUtc();
        Notice.Expired(Item, 30);
        const auto* Banner = Notice.findChild<fm::ui::Banner*>(); QVERIFY(Banner);
        QVERIFY(Banner->text().contains("30"));
        QVERIFY(Banner->detail().contains(hc::ui::DraftNotice::Time(Item)));
        Item.touched_ = {};
        Notice.Expired(Item, 30);
        QCOMPARE(Banner->detail(), QString("Synthetic · 탭과 고른 위치는 그대로입니다."));
        Item.title_.clear();
        Notice.Expired(Item, 30);
        QCOMPARE(Banner->detail(), QString("탭과 고른 위치는 그대로입니다."));
    }
}
void RegistryEditorTests::detailLayout()
{
    auto& Theme = fm::style::ThemeManager::instance();
    Theme.setDesign(hc::theme::ProductDesign);
    Theme.setUiFontPx(15);
    Theme.install(*qApp);
    const auto Directory = qEnvironmentVariable("HC_COMPARE_REG");
    const auto Boards = qEnvironmentVariable("HC_COMPARE_BOARDS");
    for (const bool Dark : {false, true}) {
        Theme.setScheme(Dark ? fm::style::ThemeManager::Scheme::Dark : fm::style::ThemeManager::Scheme::Light);
        QWidget Pane;
        Pane.resize(946, 750);
        Pane.setAutoFillBackground(true);
        auto Colors = Pane.palette();
        Colors.setColor(QPalette::Window, Theme.colors()[fm::style::Token::Surface]);
        Pane.setPalette(Colors);
        auto* Title = hc::ui::ValueDetailTitle(&Pane);
        Title->setText("HideFileExt");
        // 두 칸에서는 단독 모드 전용 상세 닫기 단추가 숨겨진다.
        auto* Row = new QHBoxLayout;
        Row->addWidget(Title, 1);
        auto* Notice = new hc::ui::DraftNotice(&Pane);
        auto* Body = hc::ui::ValueDetailBody(&Pane, Row, Notice);
        Notice->Show(tr("저장하지 않은 변경을 되살렸습니다"), tr("12-27 18:42에 고치던 값입니다. 레지스트리의 값은 아직 0x00000001 (1)입니다."));
        auto* Tabs = hc::ui::ValueDetailTabs(&Pane);
        Body->addWidget(Tabs, 1);
        auto* Editor = new RegistryValueEditor(&Pane);
        auto* Pages = new fm::ui::ContentStack(&Pane);
        Pages->addWidget(Editor);
        Pages->addWidget(new RegistryPolicyEditor(&Pane));
        for (const auto& Label : {tr("설명"), tr("연결"), tr("데이터"), tr("키 정보")}) {
            auto* Area = new fm::ui::ScrollPanel(Tabs);
            if (Tabs->count() == 2) Area->setContentWidget(Pages);
            Tabs->addTab(Area, Label);
        }
        Tabs->setCurrentIndex(2);
        auto* Actions = new hc::ui::ValueDetailActions(&Pane);
        Body->addWidget(Actions);
        auto* Edit = Actions->Add("hc.registry.detail.edit", tr("값 편집"), "F4");
        auto* Export = Actions->Add("hc.registry.detail.export", tr("내보내기"));
        QVERIFY(Editor->SetValue({"HideFileExt", REG_DWORD, RegistryValueCodec::EncodeNumber(REG_DWORD, 1).value}));
        auto* Number = Editor->findChild<fm::ui::UnsignedNumberEdit*>();
        auto* Save = Editor->findChild<fm::ui::Button*>("hc.registry.save");
        auto* Cancel = Editor->findChild<fm::ui::Button*>("hc.registry.cancel");
        auto* Heading = Editor->findChild<fm::ui::Label*>("hc.registry.heading");
        QVERIFY(Number && Save && Cancel && Heading);
        QVERIFY(!Save->isEnabled()); QCOMPARE(Save->role(), fm::ui::Button::Normal);
        Number->setDraft("0");
        Pane.show();
        Editor->FocusEditor();
        Number->editor()->deselect();
        Number->editor()->setCursorPosition(1);
        QTest::qWait(75);
        const auto Rect = [&](QWidget* Item) { return QRect(Item->mapTo(&Pane, QPoint()), Item->size()); };
        const auto* Banner = Notice->findChild<fm::ui::Banner*>();
        QVERIFY(Banner);
        const auto Bar = QRect(Banner->mapTo(&Pane, QPoint()), Banner->size());
        const auto Field = Rect(Number->editor());
        const auto Tab = Rect(Tabs->tabBar());
        if (!Directory.isEmpty()) {
            const QImage Reference(QDir(Boards).filePath(Dark ? "RestoreRegDark.png" : "RestoreReg.png"));
            QVERIFY(!Reference.isNull());
            const auto Shot = Pane.grab();
            QImage Comparison(Shot.width()*2, Shot.height(), QImage::Format_RGB32);
            QPainter Paint(&Comparison);
            Paint.setRenderHint(QPainter::SmoothPixmapTransform);
            Paint.drawImage(QRect(QPoint(), Shot.size()), Reference, QRect(965, 113, 946, 750));
            Paint.drawImage(QRect(QPoint(Shot.width(), 0), Shot.size()), Shot.toImage());
            Paint.end();
            const auto Name = QString("cmp-reg-%1-%2.png").arg(Dark ? "dark" : "light").arg(qRound(Pane.devicePixelRatioF()*100));
            QVERIFY(Comparison.save(QDir(Directory).filePath(Name)));
            qInfo() << Name << Rect(Title) << Bar << Tab << Rect(Heading) << Field << Rect(Save) << Rect(Cancel)
                    << Rect(Actions) << Rect(Edit) << Rect(Export);
        }
        QCOMPARE(QFontInfo(Title->font()).pixelSize(), 20);
        QCOMPARE(Title->font().weight(), QFont::Normal);
        QCOMPARE(Bar, QRect(16, 52, 914, 58));
        QCOMPARE(Tab.top() - Bar.bottom() - 1, 8);
        QCOMPARE(Rect(Heading).top() - Tab.bottom() - 1, 16);
        QCOMPARE(Rect(Heading).left(), 16);
        QCOMPARE(Field.top() - Rect(Heading).bottom() - 1, 16);
        QCOMPARE(Rect(Save).top() - Field.bottom() - 1, 16);
        QCOMPARE(Rect(Cancel).left() - Rect(Save).right() - 1, 8);
        QCOMPARE(Save->role(), fm::ui::Button::Primary);
        hc::ui::ValueDetailActions Environment(nullptr);
        auto* EnvEdit = Environment.Add("hc.environment.detail.edit", tr("값 편집"), "F4");
        auto* Follow = Environment.Add("hc.environment.detailFollow", tr("원본 따라가기"));
        Environment.resize(360, 41);
        Environment.show();
        QCoreApplication::processEvents();
        for (const auto* Button : {Edit, Export, EnvEdit, Follow}) {
            qInfo() << Button->objectName() << Button->size() << Button->sizeHint();
            QCOMPARE(Button->height(), 24);
            QVERIFY2(Button->width() >= Button->sizeHint().width(), qPrintable(Button->objectName()));
        }
        QCOMPARE(Rect(Actions), QRect(0, 709, 946, 41));
        Editor->Discard();
        for (const auto& Value : QList<RegistryValue>{
                 {"Multi", REG_MULTI_SZ, RegistryValueCodec::EncodeText(REG_MULTI_SZ, "one\ntwo").value},
                 {"Binary", REG_BINARY, QByteArray::fromHex("123456")}}) {
            QVERIFY(Editor->SetValue(Value));
            QCoreApplication::processEvents();
            QTRY_VERIFY(Rect(Save).top() > Pane.height()/2);
            QCOMPARE(Rect(Save).top() - Rect(Editor->findChild<fm::ui::ContentStack*>()).bottom() - 1, 16);
        }
    }
}
QTEST_MAIN(RegistryEditorTests)
