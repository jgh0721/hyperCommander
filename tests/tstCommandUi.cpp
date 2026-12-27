#include <QtTest>
#include <QTranslator>
#include "UniqueLibs/commandLineExecution.hpp"
#include <QTemporaryDir>
#include <QLineEdit>
#include "UniqueLibs/renameSelection.hpp"
#include "UniqueLibs/navigationError.hpp"
#include "UniqueLibs/userMenu.hpp"
#include "UniqueLibs/tabs/tabSettings.hpp"
#include "UniqueLibs/commandUiWidgets.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/settings/fileColorRules.hpp"
#include "UniqueLibs/itemSelection.hpp"
#include "commonLibs/Qt/elidedLabel.hpp"
#include <QVBoxLayout>
#include <QPushButton>
#include "UniqueLibs/internetFile.hpp"
#include "UniqueLibs/fileContextProbes.hpp"

using namespace hc::ui;
namespace {
QString LinearCommandId(const QString& Name)
{
    if (Name == "hc.audio.preview") return "hc.audio.playPause";
    if (Name.compare("hc.file.context", Qt::CaseInsensitive) == 0) return "hc.file.contextMenu";
    static const auto Aliases = hc::defaults::CommandAliases();
    for (auto It = Aliases.cbegin(); It != Aliases.cend(); ++It)
        if (It.key().compare(Name, Qt::CaseInsensitive) == 0 || It.value().compare(Name, Qt::CaseInsensitive) == 0) return It.value();
    for (const auto& Command : hc::defaults::Commands())
        if (QString(Command.Name).compare(Name, Qt::CaseInsensitive) == 0) return Command.Name;
    return Name;
}

TyHC_COMMAND LinearFindCommand(const QString& Name)
{
    const auto Id = LinearCommandId(Name);
    for (const auto& Command : hc::defaults::Commands())
        if (LinearCommandId(Command.Name) == Id) return Command;
    return {};
}

QByteArray MenuBytes(const QString& Command = "hc.file.copy", const QString& Label = "복사")
{
    const QJsonArray Items{QJsonObject{{"id", "copy"}, {"command", Command}, {"label", Label}},
        QJsonObject{{"type", "separator"}}, QJsonObject{{"id", "tools"}, {"section", "automation"}}};
    const QJsonArray Menus{QJsonObject{{"id", "file"}, {"label", "파일(&F)"}, {"items", Items}}};
    return QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"menus", Menus}}).toJson();
}
bool Write(const QString& Path, const QByteArray& Bytes)
{
    QFile File(Path); return File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size();
}
}
class CommandUiTests : public QObject {
    Q_OBJECT
private slots:
    void tabMenuMigration()
    {
        using hc::settings::Repository;
        const auto Bytes = [](const QString& Path) { QFile File(Path); return File.open(QIODevice::ReadOnly) ? File.readAll() : QByteArray{}; };
        const auto Write = [](const QString& Path, const QByteArray& Data) { QFile File(Path); return File.open(QIODevice::WriteOnly) && File.write(Data) == Data.size(); };
        const auto Fresh = hc::defaults::MenuBarDefaults();
        const auto Items = [](const QByteArray& Data) {
            for (const auto& Menu : QJsonDocument::fromJson(Data).object()["menus"].toArray()) if (Menu.toObject()["id"] == "tabs") return Menu.toObject()["items"].toArray();
            return QJsonArray{};
        };
        const auto Parses = [](const QByteArray& Data) { return hc::ui::MenuDefinition::Parse(Data, {}, {"plugins", "automation", "tabColor", "tabLock", "tabRecent", "tabGroups"}).error_; };
        QCOMPARE(Parses(Fresh), QString());
        const auto Entry = [](const char* Id, const char* Command, const QString& Label) { return QJsonObject{{"id", Id}, {"command", Command}, {"label", Label}}; };
        const QJsonArray Stock{Entry("newtab", "hc.tab.new", QStringLiteral("새 탭")), Entry("closetab", "hc.tab.close", QStringLiteral("탭 닫기")),
            Entry("prevtab", "hc.tab.previous", QStringLiteral("이전 탭")), Entry("nexttab", "hc.tab.next", QStringLiteral("다음 탭"))};
        const auto File = [&](const QJsonArray& Tabs) { return QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"menus", QJsonArray{QJsonObject{{"id", "tabs"}, {"label", QStringLiteral("탭(&T)")}, {"items", Tabs}}}}}).toJson(); };
        QTemporaryDir Temp; const auto Path = hc::defaults::MenuBarFile(Temp.path());
        {   // 고치지 않은 옛 메뉴는 새 메뉴로 바뀐다.
            Repository Settings(Temp.path()); QVERIFY(Write(Path, File(Stock)));
            hc::tabs::MigrateTabMenu(Path, Fresh, Settings);
            QCOMPARE(Items(Bytes(Path)), Items(Fresh)); QCOMPARE(Parses(Bytes(Path)), QString());
            // 한 번만 한다.
            QVERIFY(Write(Path, File(Stock))); hc::tabs::MigrateTabMenu(Path, Fresh, Settings); QCOMPARE(Items(Bytes(Path)), Stock);
        }
        QTemporaryDir Other; const auto Second = hc::defaults::MenuBarFile(Other.path());
        {   // 고친 메뉴는 순서와 이름을 두고 빠진 항목만 끝에 더한다.
            Repository Settings(Other.path());
            const QJsonArray Own{Entry("mine", "hc.tab.new", QStringLiteral("내 새 탭(&O)")), Entry("closetab", "hc.tab.close", QStringLiteral("탭 닫기"))};
            QVERIFY(Write(Second, File(Own))); hc::tabs::MigrateTabMenu(Second, Fresh, Settings);
            const auto Now = Items(Bytes(Second));
            QVERIFY(Now.size() > Own.size()); QCOMPARE(Now[0], Own[0]); QCOMPARE(Now[1], Own[1]);
            int New = 0; for (const auto& Item : Now) New += Item.toObject()["command"] == "hc.tab.new"; QCOMPARE(New, 1);
            QVERIFY2(Parses(Bytes(Second)).isEmpty(), qPrintable(Parses(Bytes(Second))));
        }
    }
    void indexedCommandLookup_data()
    {
        QTest::addColumn<QString>("Name");
        QStringList Inputs{QString{}, QStringLiteral(""), "hc.unknown.MixedCase", "cm_Unknown", " hc.file.copy",
            "hc.file.copy ", "hc.file.copy/extra", QString::fromUtf8("hc.알수없음.😀"),
            "hc.audio.preview", "hc.file.context", QString::fromUtf8("hc.ſyſtem.refreſhPauſe"),
            QString::fromUtf8("hc.search.focuſ"), QString::fromUtf8("hc.COMMANDLİNE.execute"),
            QString::fromUtf8("hc.commandlıne.execute"), QString::fromUtf8("hc.ﬁle.copy")};
        for (const auto& Command : hc::defaults::Commands()) Inputs.append(Command.Name);
        const auto Aliases = hc::defaults::CommandAliases();
        for (auto It = Aliases.cbegin(); It != Aliases.cend(); ++It) { Inputs.append(It.key()); Inputs.append(It.value()); }
        int Row = 0;
        for (const auto& Input : Inputs) {
            auto Mixed = Input;
            for (qsizetype Index = 0; Index < Mixed.size(); ++Index)
                Mixed[Index] = Index % 2 ? Mixed[Index].toUpper() : Mixed[Index].toLower();
            for (const auto& Name : {Input, Input.toLower(), Input.toUpper(), Mixed})
                QTest::newRow(qPrintable(QString::number(Row++))) << Name;
        }
    }
    void indexedCommandLookup()
    {
        QFETCH(QString, Name);
        const auto ExpectedId = LinearCommandId(Name);
        QCOMPARE(hc::defaults::CommandId(Name), ExpectedId);
        QCOMPARE(hc::defaults::CommandId(Name).isNull(), ExpectedId.isNull());
        const auto Expected = LinearFindCommand(Name);
        const auto Actual = FindCommand(Name);
        QCOMPARE(Actual.Name, Expected.Name);
        QCOMPARE(Actual.Default, Expected.Default);
        QCOMPARE(Actual.Desc, Expected.Desc);
    }
    void indexedShortcutKeys()
    {
        // Exercise aliases, overrides/removals, unknown extensions and all four
        // scopes against the existing per-command key collection/sort contract.
        const QJsonObject Overrides{{"Ctrl+Alt+Y", "cm_CopyOtherPanel"}, {"F5", QJsonValue::Null},
            {"Ctrl+F12", "hc.audio.preview"}, {"commandLine", QJsonObject{{"Ctrl+R", "hc.commandLine.execute"}}},
            {"processView", QJsonObject{{"F2", QJsonValue::Null}, {"Ctrl+Alt+P", "hc.process.properties"}}},
            {"serviceView", QJsonObject{{"Ctrl+Alt+S", "hc.service.start"}}}};
        for (const auto& General : {QJsonObject{}, QJsonObject{{"shortcutPreset", "product"}},
                QJsonObject{{"useBuiltInShortcuts", false}}}) {
            for (const auto Scope : {InputScope::Global, InputScope::CommandLine, InputScope::ProcessView, InputScope::ServiceView}) {
                auto Values = Scope == InputScope::Global ? EffectiveShortcuts(General, Overrides) : EffectiveScopeShortcuts(Overrides, Scope);
                Values[QKeySequence("Ctrl+Shift+F12")[0]] = QLatin1String("hc.extension.Unknown");
                const auto Index = IndexCommandKeys(Values);
                for (const auto& Command : hc::defaults::Commands())
                    QCOMPARE(Index.value(CommandId(Command.Name)), CommandKeys(Values, Command.Name));
                QCOMPARE(Index.value("hc.extension.Unknown"), CommandKeys(Values, "hc.extension.Unknown"));
            }
        }
        const TyMapShortcutToCMDStr Multiple{{QKeySequence("Ctrl+F5")[0], QLatin1String("hc.file.copy")},
            {QKeySequence("F5")[0], QLatin1String("cm_CopyOtherPanel")}, {QKeySequence("Alt+C")[0], QLatin1String("hc.file.copy")},
            {QKeySequence("Ctrl+C")[0], QLatin1String("hc.file.copy")}};
        const auto Keys = IndexCommandKeys(Multiple).value("hc.file.copy");
        QCOMPARE(Keys.front(), QKeySequence("F5"));
        QCOMPARE(Keys, CommandKeys(Multiple, "hc.file.copy"));
    }
    void commandLinePromptElision()
    {
        QCOMPARE(CommandLinePrompt("C:\\work"), QString("C:\\work>"));
        QCOMPARE(CommandLinePrompt("C:\\work>"), QString("C:\\work>"));
        const auto Path = QStringLiteral("D:\\작업 폴더\\매우 긴 상위 디렉터리\\추가 경로\\현재 작업 폴더");
        const auto Short = CommandLinePrompt(Path);
        QCOMPARE(Short.toUcs4().size(), 36);
        QVERIFY(Short.startsWith("D:\\"));
        QVERIFY(Short.contains("..."));
        QVERIFY(Short.endsWith("현재 작업 폴더>"));
        const auto Unicode = QString::fromUcs4(U"D:\\😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀😀");
        const auto Elided = CommandLinePrompt(Unicode);
        QCOMPARE(Elided.toUcs4().size(), 36);
        QVERIFY(!Elided.contains(QChar::ReplacementCharacter));
        QCOMPARE(QString::fromUtf8(Elided.toUtf8()), Elided);
    }
    void commandLineContextualKeys()
    {
        const auto Keys = EffectiveShortcuts({}, {});
        QCOMPARE(CommandLineShortcut(QKeyEvent(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier), {}), QString("hc.commandLine.execute"));
        QCOMPARE(CommandLineShortcut(QKeyEvent(QEvent::KeyPress, Qt::Key_Enter, Qt::ShiftModifier | Qt::KeypadModifier), {}), QString("hc.commandLine.keepOpen"));
        QVERIFY(CommandLineShortcut(QKeyEvent(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier), {}).isEmpty());
        const QJsonObject Overrides{{"commandLine", QJsonObject{{"Return", QJsonValue::Null}, {"Ctrl+R", "hc.commandLine.keepOpen"}}}};
        const auto Custom = EffectiveShortcuts({}, Overrides);
        QVERIFY(CommandLineShortcut(QKeyEvent(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier), Overrides).isEmpty());
        QCOMPARE(CommandLineShortcut(QKeyEvent(QEvent::KeyPress, Qt::Key_R, Qt::ControlModifier), Overrides), QString("hc.commandLine.keepOpen"));
        QCOMPARE(Custom.value(QKeyCombination(Qt::Key_Return)), Keys.value(QKeyCombination(Qt::Key_Return)));
        QCOMPARE(ShortcutCommand(QKeyEvent(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier), Keys), QString("hc.navigate.open"));
    }
    void commandLineSavedPanelBindings()
    {
        // SaveSettings materializes every effective panel key. Such a snapshot
        // used to turn off both command-input defaults after opening settings.
        for (const auto* Preset : {"legacy", "prototype"}) {
            const QJsonObject General{{"shortcutPreset", Preset}};
            const auto Keys = EffectiveShortcuts(General, {});
            QJsonObject Saved;
            for (auto It = Keys.begin(); It != Keys.end(); ++It)
                Saved[QKeySequence(It.key()).toString(QKeySequence::PortableText)] = CommandId(It.value());
            for (const auto Key : {Qt::Key_Return, Qt::Key_Enter}) {
                QCOMPARE(CommandLineShortcut(QKeyEvent(QEvent::KeyPress, Key, Qt::NoModifier), Saved), QString("hc.commandLine.execute"));
                QCOMPARE(CommandLineShortcut(QKeyEvent(QEvent::KeyPress, Key, Qt::ShiftModifier), Saved), QString("hc.commandLine.keepOpen"));
            }
            QCOMPARE(EffectiveShortcuts(General, Saved), Keys);
            Saved["Return"] = QJsonValue::Null;
            QCOMPARE(CommandLineShortcut(QKeyEvent(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier), Saved), QString("hc.commandLine.execute"));
            QCOMPARE(ShortcutCommand(QKeyEvent(QEvent::KeyPress, Qt::Key_Slash, Qt::ControlModifier), Keys), QString("hc.commandLine.activate"));
        }
        const QJsonObject Legacy{{"Return", "hc.commandLine.keepOpen"}, {"Ctrl+R", "hc.commandLine.execute"}};
        QCOMPARE(CommandLineShortcut(QKeyEvent(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier), Legacy), QString("hc.commandLine.keepOpen"));
        QCOMPARE(CommandLineShortcut(QKeyEvent(QEvent::KeyPress, Qt::Key_R, Qt::ControlModifier), Legacy), QString("hc.commandLine.execute"));
        QCOMPARE(ShortcutCommand(QKeyEvent(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier), EffectiveShortcuts({}, Legacy)), QString("hc.navigate.open"));
        auto Scoped = Legacy;
        Scoped["commandLine"] = QJsonObject{{"Return", QJsonValue::Null}, {"Ctrl+C", "hc.commandLine.execute"}};
        QVERIFY(CommandLineShortcut(QKeyEvent(QEvent::KeyPress, Qt::Key_Enter, Qt::KeypadModifier), Scoped).isEmpty());
        QVERIFY(CommandLineShortcut(QKeyEvent(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier), Scoped).isEmpty());
        const QJsonObject Disabled{{"Ctrl+/", QJsonValue::Null}};
        QVERIFY(CommandKeys(EffectiveShortcuts({}, Disabled), "hc.commandLine.activate").isEmpty());
        const QJsonObject Rebound{{"Ctrl+/", "hc.jobs.show"}};
        QCOMPARE(ShortcutCommand(QKeyEvent(QEvent::KeyPress, Qt::Key_Slash, Qt::ControlModifier), EffectiveShortcuts({}, Rebound)), QString("hc.jobs.show"));
    }
    void commandLineLaunchPlans()
    {
        using namespace hc::ui::commandLine;
        const auto Cwd = QDir::tempPath();
        for (const bool Keep : {false, true}) {
            const auto Bare = Plan("cmd", Cwd, Keep);
            QVERIFY(Bare.program_.endsWith("cmd.exe", Qt::CaseInsensitive));
            QVERIFY(Bare.arguments_.isEmpty());
            QCOMPARE(Plan("cmd /C echo done", Cwd, Keep).arguments_, QString("/C echo done"));
            QCOMPARE(Plan("cmd /K echo done", Cwd, Keep).arguments_, QString("/K echo done"));
            QCOMPARE(Plan("cmd /K echo done > result.txt", Cwd, Keep).arguments_, QString("/K echo done > result.txt"));
        }
        QCOMPARE(Plan("echo hello | findstr hello > out.txt", Cwd, false).arguments_,
            QString("/D /S /C \"echo hello | findstr hello > out.txt\""));
        QCOMPARE(Plan("copy con xxx.bat", Cwd, true).arguments_, QString("/D /S /K \"copy con xxx.bat\""));
        QVERIFY(HasShellSyntax("cd sub && dir"));
        QVERIFY(HasShellSyntax("cd %TEMP%"));
        QVERIFY(!HasShellSyntax("cd \"한글 & 공백\""));
        const auto Quoted = QString("\"%1\" /C echo done").arg(qEnvironmentVariable("COMSPEC"));
        QCOMPARE(Plan(Quoted, Cwd, true).arguments_, QString("/C echo done"));
        QVERIFY(!Launch(Plan("cmd", Cwd, false), "\\\\server\\share").isEmpty());
        QVERIFY(!Launch(Plan("cmd", Cwd, false), Cwd + "/hc-no-such-directory").isEmpty());
    }
    void commandLineDetachedRedirection()
    {
        using namespace hc::ui::commandLine;
        QTemporaryDir Root; QVERIFY(Root.isValid());
        const auto Cwd = Root.path() + "/한글 공백";
        QVERIFY(QDir().mkpath(Cwd));
        const auto Command = QStringLiteral("(echo first&echo second) | findstr second > \"결과 파일.txt\"");
        QVERIFY2(Launch(Plan(Command, Cwd, false), Cwd).isEmpty(), "detached launch failed");
        const auto Path = Cwd + "/결과 파일.txt";
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo(Path).size() > 0, 5000);
        QFile Result(Path); QVERIFY(Result.open(QIODevice::ReadOnly));
        QCOMPARE(Result.readAll().trimmed(), QByteArray("second"));
        const auto Program = Cwd + "/한글 도구.exe";
        QVERIFY(QFile::copy(qEnvironmentVariable("COMSPEC"), Program));
        const auto Direct = QString("\"%1\" /D /C \"echo quoted>direct.txt\"").arg(Program);
        const auto DirectPlan = Plan(Direct, Cwd, false);
        QCOMPARE(QDir::fromNativeSeparators(DirectPlan.program_), Program);
        QVERIFY(Launch(DirectPlan, Cwd).isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo(Cwd + "/direct.txt").size() > 0, 5000);
        QVERIFY(Launch(Plan("cd .. && cd > cwd.txt", Cwd, false), Cwd).isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo(Root.path() + "/cwd.txt").size() > 0, 5000);
    }

    void compareCommandShortcut()
    {
        for (const auto& Preset : {"legacy", "prototype"}) {
            const auto Keys = EffectiveShortcuts({{"shortcutPreset", Preset}}, {});
            QCOMPARE(CommandId(Keys.value(QKeyCombination(Qt::ControlModifier, Qt::Key_O))), QString("hc.file.compare"));
            QString Invoked; const QKeyEvent Event(QEvent::KeyPress, Qt::Key_O, Qt::ControlModifier);
            QVERIFY(InvokeShortcut(Event, Keys, [&](const QString& Id) { Invoked = Id; return true; })); QCOMPARE(Invoked, QString("hc.file.compare"));
            QCOMPARE(CommandId(EffectiveShortcuts({{"shortcutPreset", Preset}}, {{"Ctrl+O", "hc.jobs.show"}}).value(QKeyCombination(Qt::ControlModifier, Qt::Key_O))), QString("hc.jobs.show"));
            QVERIFY(!EffectiveShortcuts({{"shortcutPreset", Preset}}, {{"Ctrl+O", QJsonValue::Null}}).contains(QKeyCombination(Qt::ControlModifier, Qt::Key_O)));
        }
        bool Found = false; for (const auto& Command : hc::defaults::BusCommands()) Found |= Command.id_ == "hc.file.compare";
        QVERIFY(Found);
    }
    void jobsCommandShortcut()
    {
        const QKeyEvent Event(QEvent::KeyPress, Qt::Key_J, Qt::ControlModifier);
        for (const auto& Preset : {"legacy", "prototype"}) {
            const QJsonObject General{{"shortcutPreset", Preset}};
            QCOMPARE(ShortcutCommand(Event, EffectiveShortcuts(General, {})), QString("hc.jobs.show"));
            QCOMPARE(ShortcutCommand(Event, EffectiveShortcuts(General, {{"Ctrl+J", "hc.file.compare"}})), QString("hc.file.compare"));
            QVERIFY(ShortcutCommand(Event, EffectiveShortcuts(General, {{"Ctrl+J", QJsonValue::Null}})).isEmpty());
        }
    }
    void itemSelectionConditionsAndGroups()
    {
        using namespace hc::selection;
        Matcher M; Criteria C; C.pattern_ = "*.jpg; *.png"; C.exclude_ = "*_backup.*";
        QVERIFY(M.Compile(C).isEmpty());
        QVERIFY(M.Matches({"COVER.JPG", 0, 100, false}));
        QVERIFY(!M.Matches({"cover_backup.png", 0, 100, false}));
        QVERIFY(!M.Matches({"folder.png", 0x10, 0, false}));
        QVERIFY(!M.Matches({"..", 0x10, 0, false}));
        C.pattern_ = "*.*"; QVERIFY(M.Compile(C).isEmpty()); QVERIFY(M.Matches({"README", 0, 0, false}));
        C.pattern_ = "["; C.syntax_ = Syntax::Regex; QVERIFY(!M.Compile(C).isEmpty());
        C.pattern_ = "^cover\\.jpg$"; QVERIFY(M.Compile(C).isEmpty()); QVERIFY(M.Matches({"cover.jpg", 0, 0, false}));
        C.caseSensitive_ = true; QVERIFY(M.Compile(C).isEmpty()); QVERIFY(!M.Matches({"COVER.JPG", 0, 0, false}));
        QVERIFY(hc::selection::Groups({}).isEmpty());
        QVERIFY(hc::selection::Groups(hc::settings::FileColorRules::Empty()).isEmpty());
        const QJsonObject Rule{{"id", "custom"}, {"name", "recent-doc"}, {"join", "all"}, {"enabled", true},
            {"conditions", QJsonArray{QJsonObject{{"type", "extension"}, {"op", "in"}, {"value", "pdf,hwpx"}},
                QJsonObject{{"type", "size"}, {"op", "ge"}, {"value", "2"}, {"unit", "MiB"}}}}};
        auto Disabled = Rule; Disabled["id"] = "disabled"; Disabled["name"] = "disabled-doc"; Disabled["enabled"] = false;
        const auto UserGroups = hc::selection::Groups({{"version", 2}, {"mode", "first"}, {"groups", QJsonArray{Disabled, Rule}}});
        QCOMPARE(UserGroups.size(), 1); QCOMPARE(UserGroups.front().id_, "user:custom"); QCOMPARE(UserGroups.front().name_, "recent-doc");
        C = {}; C.groupId_ = UserGroups.front().id_; C.group_ = UserGroups.front().rule_;
        QVERIFY(M.Compile(C).isEmpty()); QVERIFY(!M.Matches({"report.pdf", 0, 1024, false}));
        QVERIFY(M.Matches({"report.pdf", 0, 3 * 1048576, false}));
        QVERIFY(M.Matches({"한글.HWPX", 0, 3 * 1048576, false}));
        QVERIFY(!M.Matches({"image.png", 0, 3 * 1048576, false}));
        C.group_ = {}; QVERIFY(!M.Compile(C).isEmpty());
        const QJsonObject LegacyRule{{"id", "legacy"}, {"name", "legacy-doc"}, {"join", "all"},
            {"conditions", QJsonArray{QJsonObject{{"type", "extension"}, {"value", "pdf"}},
                QJsonObject{{"type", "sizeMore"}, {"value", "100"}}}}};
        const auto LegacyGroups = hc::selection::Groups({{"version", 1}, {"mode", "first"}, {"groups", QJsonArray{LegacyRule}}});
        QCOMPARE(LegacyGroups.size(), 1); C.groupId_ = LegacyGroups.front().id_; C.group_ = LegacyGroups.front().rule_;
        QVERIFY(M.Compile(C).isEmpty()); QVERIFY(M.Matches({"report.pdf", 0, 101, false}));
        QVERIFY(!M.Matches({"report.pdf", 0, 100, false}));
        const auto Retired = Criteria::Load({{"groupId", "builtin.document"}, {"pattern", "*.pdf; *.hwpx"}});
        QVERIFY(Retired.groupId_.isEmpty()); QVERIFY(M.Compile(Retired).isEmpty());
        QVERIFY(M.Matches({"report.pdf", 0, 0, false})); QVERIFY(!M.Matches({"image.png", 0, 0, false}));
    }
    void itemSelectionAdvancedAndSetOperations()
    {
        using namespace hc::selection;
        Criteria C; C.advanced_ = true; C.pattern_ = "*.jpg"; C.size_ = "2"; C.modified_ = QDate(2026, 10, 13);
        Matcher M; QVERIFY(M.Compile(C).isEmpty());
        hc::settings::FileRuleInput Input{"photo.jpg", 0, 3 * 1048576, false};
        Input.modifiedUtcMs_ = C.modified_.startOfDay().toMSecsSinceEpoch(); QVERIFY(M.Matches(Input));
        Input.modifiedUtcMs_.reset(); QVERIFY(!M.Matches(Input));
        C.all_ = false; QVERIFY(M.Compile(C).isEmpty()); QVERIFY(M.Matches(Input));
        C.exclude_ = "*.jpg"; QVERIFY(M.Compile(C).isEmpty()); QVERIFY(!M.Matches(Input));
        C.size_ = "nan"; QVERIFY(!M.Compile(C).isEmpty()); C.size_ = "-1"; QVERIFY(!M.Compile(C).isEmpty());
        C.size_ = "1e100"; QVERIFY(!M.Compile(C).isEmpty());
        for (const bool Before : {false, true}) for (const bool Match : {false, true}) {
            QCOMPARE(Matcher::Selected(Operation::Add, Before, Match), Before || Match);
            QCOMPARE(Matcher::Selected(Operation::Remove, Before, Match), Before && !Match);
            QCOMPARE(Matcher::Selected(Operation::Replace, Before, Match), Match);
            QCOMPARE(Matcher::Selected(Operation::Intersect, Before, Match), Before && Match);
        }
        const auto Encoded = C.Save(); QCOMPARE(Criteria::Load(Encoded).Save(), Encoded);
    }
    void changingStatusKeepsLayout()
    {
        QWidget Window;auto* Layout=new QVBoxLayout(&Window);auto* Status=new hc::qt::ElidedLabel(&Window);
        Status->SetLineCount(4);Status->setWordWrap(true);Layout->addWidget(Status);
        auto* Footer=new QPushButton("Apply",&Window);Layout->addWidget(Footer);Window.resize(420,220);Window.show();
        QCoreApplication::processEvents();const auto Size=Window.size();const auto Bounds=Footer->geometry();const auto LabelBounds=Status->geometry();
        for(const auto& Text:QStringList{"", "Scanning...", QString(4000,'x'), "one\ntwo\nthree\nfour\nfive"}) {
            Status->SetText(Text);QCoreApplication::processEvents();
            QCOMPARE(Window.size(),Size);QCOMPARE(Footer->geometry(),Bounds);QCOMPARE(Status->geometry(),LabelBounds);QCOMPARE(Status->toolTip(),Text);
        }
    }
    void mediaDefaultShortcuts()
    {
        const auto Keys=EffectiveShortcuts({}, {});
        const auto Command=[&](Qt::Key Key){return CommandId(Keys.value(QKeyCombination(Qt::ControlModifier|Qt::AltModifier,Key)));};
        QCOMPARE(Command(Qt::Key_Up),"hc.audio.playPause");QCOMPARE(Command(Qt::Key_Down),"hc.audio.stop");
        QCOMPARE(Command(Qt::Key_Left),"hc.audio.prev");QCOMPARE(Command(Qt::Key_Right),"hc.audio.next");
        const auto Migrated = EffectiveShortcuts({}, {{"Ctrl+Alt+P", "hc.audio.preview"}});
        QCOMPARE(CommandId(Migrated.value(QKeySequence("Ctrl+Alt+P")[0])), "hc.audio.playPause");
        for (const auto& Entry : hc::defaults::Commands()) QVERIFY(QString(Entry.Name) != "hc.audio.preview");
        QJsonObject Document{{"general", QJsonObject{{"globalShortcuts", QJsonObject{{"hc.audio.preview", false}}}}}};
        hc::defaults::MigrateCommandSettings(Document);
        const auto Global = Document["general"].toObject()["globalShortcuts"].toObject();
        QVERIFY(!Global.contains("hc.audio.preview"));
        QVERIFY(Global.contains("hc.audio.playPause"));
        QVERIFY(!Global["hc.audio.playPause"].toBool());
    }
    void folderSizeSelection()
    {
        using namespace hc::selection;
        Criteria C; C.advanced_ = true; C.scope_ = Scope::Folders; C.pattern_ = "*"; C.size_ = "0"; C.minimumSize_ = false;
        Matcher M; QVERIFY(M.Compile(C).isEmpty());
        QVERIFY(M.Matches({"empty", 0x10, 0, false}));
        QVERIFY(!M.Matches({"nonempty", 0x10, 1, false}));
        QVERIFY(!M.Matches({"unknown", 0x10, 0, false}, nullptr, nullptr, false));
        C.minimumSize_ = true; C.size_ = "1"; QVERIFY(M.Compile(C).isEmpty());
        QVERIFY(M.Matches({"large", 0x10, 1048576, false}));
        QVERIFY(!M.Matches({"small", 0x10, 1048575, false}));
    }
    void itemSelectionShortcutsAndOverrides()
    {
        for (const auto& Preset : {"legacy", "prototype"}) {
            const auto Keys = EffectiveShortcuts({{"shortcutPreset", Preset}}, {});
            const auto Command = [&](Qt::KeyboardModifiers Mod, Qt::Key Key) { return CommandId(Keys.value(QKeyCombination(Mod, Key))); };
            QCOMPARE(Command(Qt::ControlModifier, Qt::Key_Equal), "hc.selection.select");
            QCOMPARE(Command(Qt::ControlModifier, Qt::Key_Minus), "hc.selection.deselect");
            QCOMPARE(Command(Qt::KeypadModifier, Qt::Key_Plus), "hc.selection.select");
            QCOMPARE(Command(Qt::KeypadModifier, Qt::Key_Minus), "hc.selection.deselect");
            QCOMPARE(Command(Qt::ControlModifier, Qt::Key_A), "hc.archive.create");
        }
        const auto Keys = EffectiveShortcuts({}, {{"Ctrl+=", "hc.file.copy"}, {"Ctrl+-", QJsonValue::Null}});
        QCOMPARE(CommandId(Keys.value(QKeyCombination(Qt::ControlModifier, Qt::Key_Equal))), "hc.file.copy");
        QVERIFY(!Keys.contains(QKeyCombination(Qt::ControlModifier, Qt::Key_Minus)));
    }
    void navigationErrorDescriptions()
    {
        using namespace hc::storage;
        for (const auto& Error : {Error{ErrorCategory::AccessDenied, "win32:5"},
            Error{ErrorCategory::NotFound, "win32:3"},
            Error{ErrorCategory::Unavailable, "provider-session-closed"}}) {
            const auto Text = DescribeNavigationError(Error, "D:/folder");
            QVERIFY(!Text.summary_.isEmpty()); QVERIFY(!Text.recovery_.isEmpty());
            QVERIFY(!Text.summary_.contains(QString::fromStdString(Error.code_)));
            QVERIFY(!Text.recovery_.contains(QString::fromStdString(Error.code_)));
            QVERIFY(Text.details_.contains(QString::fromStdString(Error.code_)));
            QVERIFY(Text.details_.contains("D:\\folder"));
        }
        for (const auto& Path : {"\\\\tsclient", "\\\\TSCLIENT\\D", "//tsclient/D/folder"}) {
            const auto Text = DescribeNavigationError({ErrorCategory::Unavailable, "win32:1707"}, Path);
            QVERIFY(Text.summary_.contains(QStringLiteral("원격 데스크톱")));
            QVERIFY(Text.recovery_.contains(QStringLiteral("드라이브")));
            QVERIFY(Text.details_.contains("win32:1707"));
            QVERIFY(Text.details_.contains(QStringLiteral("Windows 오류:")));
            QVERIFY(!Text.summary_.contains("1707")); QVERIFY(!Text.recovery_.contains("1707"));
        }
        const auto Missing = DescribeNavigationError({ErrorCategory::Unavailable, "rdp-drives-unavailable"}, "\\\\tsclient");
        QVERIFY(Missing.summary_.contains(QStringLiteral("원격 데스크톱")));
        QVERIFY(!Missing.recovery_.contains("rdp-drives-unavailable"));
    }
    // 오류 화면 문장 표(errorPresentation.hpp · navigationError.hpp, Carbon 시안 결정 8): 제목 · 원인은 한국어 문장이고
    // 코드 · OS 원문은 세부 정보(요약 줄 · 본문)에만 들어간다. 조사는 읽는 소리로 고른다.
    void errorScreenDescriptions()
    {
        using namespace hc::storage; using namespace hc::ui;
        QCOMPARE(WithObject(QStringLiteral("main.cpp")), QStringLiteral("main.cpp를"));
        QCOMPARE(WithObject(QStringLiteral("깨진 묶음.zip")), QStringLiteral("깨진 묶음.zip을"));
        QCOMPARE(WithObject(QStringLiteral("없는 폴더")), QStringLiteral("없는 폴더를"));
        QCOMPARE(WithObject(QStringLiteral("System Volume Information")), QStringLiteral("System Volume Information을"));
        QCOMPARE(WithObject(QStringLiteral("잘린 녹음.mp3")), QStringLiteral("잘린 녹음.mp3를"));
        QCOMPARE(WithObject(QStringLiteral("Q:")), QStringLiteral("Q:를"));
        QCOMPARE(WithObject(QStringLiteral("FILE 1")), QStringLiteral("FILE 1을"));
        QCOMPARE(WithSubject(QStringLiteral("D:\\없는 파일.txt")), QStringLiteral("D:\\없는 파일.txt가"));
        // 패널 이동: 없음 · 권한 · 네트워크 · 파일로 연 압축
        const auto Missing = DescribeNavigationScreen({ErrorCategory::NotFound, "win32:3"}, "D:/Projects/없는 폴더", false);
        QCOMPARE(Missing.title_, QStringLiteral("없는 폴더를 찾을 수 없습니다"));
        QVERIFY(Missing.description_.contains("D:\\Projects")); QCOMPARE(Missing.icon_, ErrorScreenIcon::MissingFolder);
        QVERIFY(!Missing.impact_.isEmpty()); QVERIFY(Missing.summary_.startsWith("win32:3"));
        for (const auto& Text : {Missing.title_, Missing.description_, Missing.hint_, Missing.impact_}) QVERIFY(!Text.contains("win32"));
        // OS 원문(FormatMessage)은 세부 정보에만.
        QVERIFY(Missing.details_.contains("win32:3")); QVERIFY(Missing.details_.contains(DescribeWin32Error(ERROR_PATH_NOT_FOUND).description_.simplified()));
        QVERIFY(!Missing.description_.contains(DescribeWin32Error(ERROR_PATH_NOT_FOUND).description_.simplified()));
        const auto Denied = DescribeNavigationScreen({ErrorCategory::AccessDenied, "win32:5"}, "C:/System Volume Information", false);
        QVERIFY(Denied.title_.contains(QStringLiteral("접근할 권한이 없습니다"))); QCOMPARE(Denied.icon_, ErrorScreenIcon::Locked);
        const auto Network = DescribeNavigationScreen({ErrorCategory::Unavailable, "win32:53"}, "//nas-01/share/docs", false);
        QVERIFY(Network.network_); QCOMPARE(Network.icon_, ErrorScreenIcon::Reconnect);
        QVERIFY2(Network.title_.contains("\\\\nas-01\\share"), qPrintable(Network.title_));
        const auto Archive = DescribeNavigationScreen({ErrorCategory::Unsupported, "7zip-format-not-recognized"}, "D:/오류 예제/깨진 묶음.zip", true);
        QCOMPARE(Archive.title_, QStringLiteral("깨진 묶음.zip을 열 수 없습니다")); QVERIFY(Archive.impact_.contains(QStringLiteral("이 폴더에 머뭅니다")));
        // 파일 작업: 없는 대상 드라이브 · 다른 폴더 · 사용 중
        const auto Target = []() { for (char Letter = 'Z'; Letter >= 'D'; --Letter) if (!(GetLogicalDrives() & (1u << (Letter - 'A')))) return QString(QChar(Letter)) + ":"; return QString(); }();
        if (!Target.isEmpty()) {
            Error Failure{ErrorCategory::NotFound, "win32:3"}; Failure.nativePath_ = ("\\\\?\\" + Target + "\\").toStdString();
            const auto NoDrive = DescribeFileJobScreen(DescribeError(Failure),
                QStringLiteral("복사"), QStringLiteral("main.cpp"), 1, Target + "\\없는 드라이브\\대상", 0, true, false);
            QCOMPARE(NoDrive.title_, QStringLiteral("main.cpp를 복사하지 못했습니다"));
            QVERIFY2(NoDrive.description_.contains(QStringLiteral("대상 드라이브 %1").arg(Target)), qPrintable(NoDrive.description_));
            QCOMPARE(NoDrive.impact_, QStringLiteral("원본은 그대로 있습니다. 복사된 파일은 없습니다."));
            QVERIFY(NoDrive.summary_.startsWith("win32:3")); QVERIFY(!NoDrive.description_.contains("win32"));
        }
        const auto Busy = DescribeFileJobScreen(DescribeError(QStringLiteral("win32:32")), QStringLiteral("이동"), {}, 3, "D:/target", 2, false, true);
        QCOMPARE(Busy.title_, QStringLiteral("항목 3개를 이동하지 못했습니다")); QVERIFY(Busy.description_.contains(QStringLiteral("다른 프로그램")));
        QCOMPARE(Busy.impact_, QStringLiteral("이동하지 못한 항목은 그대로 있습니다."));
        // 편집기 · 뷰어 열기 실패와 비교 실패
        const auto Gone = DescribeDocumentScreen("document-file-missing", "D:/오류 예제/없는 파일.txt", Error{ErrorCategory::NotFound, "document-file-missing"});
        QCOMPARE(Gone.title_, QStringLiteral("없는 파일.txt를 열지 못했습니다")); QCOMPARE(Gone.kind_, ErrorKind::NotFound);
        QVERIFY(Gone.description_.contains("D:\\")); QVERIFY(Gone.summary_.startsWith("document-file-missing"));
        const auto Broken = DescribeDocumentScreen("document-view-load", "D:/오류 예제/손상된 보고서.pdf");
        QVERIFY(Broken.description_.contains("PDF")); QCOMPARE(Broken.icon_, ErrorScreenIcon::BrokenFile); QVERIFY(Broken.summary_.contains("pdf"));
        const auto Audio = DescribeDocumentScreen("document-view-load", "D:/잘린 녹음.mp3");
        QVERIFY(Audio.description_.contains(QStringLiteral("미디어")));
        const auto Decode = DescribeCompareScreen("document-decode-invalid-cp949", 1, "D:/손상된 보고서.pdf");
        QCOMPARE(Decode.title_, QStringLiteral("손상된 보고서.pdf를 비교하지 못했습니다")); QVERIFY(Decode.description_.contains("CP949"));
        QVERIFY(!Decode.description_.contains("document-")); QCOMPARE(Decode.summary_, QStringLiteral("document-decode-invalid-cp949"));
        const auto Lost = DescribeCompareScreen("win32:2", 1, "D:/없는 파일.txt");
        QVERIFY(Lost.title_.contains(QStringLiteral("찾을 수 없어 비교하지 못했습니다"))); QVERIFY(Lost.description_.startsWith("FILE 1 "));
    }
    void fileClipboardCommandsAndShortcuts()
    {
        const auto Descriptors = hc::defaults::BusCommands();
        for (const auto& Preset : {"legacy", "prototype"}) {
            const QJsonObject General{{"shortcutPreset", Preset}};
            for (const auto& Item : QList<QPair<QString, Qt::Key>>{{"hc.clipboard.cut", Qt::Key_X},
                {"hc.clipboard.copy", Qt::Key_C}, {"hc.clipboard.paste", Qt::Key_V}}) {
                const QKeyCombination Key(Qt::ControlModifier | Qt::AltModifier, Item.second);
                QCOMPARE(CommandId(EffectiveShortcuts(General, {}).value(Key)), Item.first);
                QCOMPARE(QString(FindCommand(Item.first).Name), Item.first);
                // 단축키로는 매개변수 없이 실행된다. 붙여넣기의 destination(문맥 메뉴 "이 폴더에 붙여넣기")은 선택 매개변수다.
                QCOMPARE(std::count_if(Descriptors.begin(), Descriptors.end(), [&](const auto& Descriptor) {
                    return Descriptor.id_ == Item.first.toStdString() && std::none_of(Descriptor.parameters_.begin(), Descriptor.parameters_.end(),
                        [](const auto& Parameter) { return Parameter.second.required_; });
                }), 1);
                const auto Text = QKeySequence(Key).toString(QKeySequence::PortableText);
                QVERIFY(!EffectiveShortcuts(General, {{Text, QJsonValue::Null}}).contains(Key));
                QCOMPARE(CommandId(EffectiveShortcuts(General, {{Text, "hc.jobs.show"}}).value(Key)), "hc.jobs.show");
            }
        }
    }
    void driveRootCommandsAndShortcuts()
    {
        const auto Descriptors = hc::defaults::BusCommands();
        for (const auto& Preset : {"legacy", "prototype"}) {
            const QJsonObject General{{"shortcutPreset", Preset}};
            const auto Keys = EffectiveShortcuts(General, {});
            for (int Offset = 0; Offset < 26; ++Offset) {
                const auto Letter = QChar::fromLatin1(char('A' + Offset));
                const auto Id = QString("hc.navigate.gotoDrive%1").arg(Letter);
                const QKeyCombination Key(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key(Qt::Key_A + Offset));
                QCOMPARE(QString(FindCommand(Id).Name), Id);
                QCOMPARE(CommandId(Id.toLower()), Id);
                QCOMPARE(CommandId(Keys.value(Key)), Id);
                QCOMPARE(std::count_if(Descriptors.begin(), Descriptors.end(), [&](const auto& Descriptor) {
                    return Descriptor.id_ == Id.toStdString() && Descriptor.parameters_.empty();
                }), 1);
                int Bindings = 0;
                for (const auto& Command : hc::defaults::Commands())
                    if (Command.Default == Key) ++Bindings;
                QCOMPARE(Bindings, 1);
                QString Invoked;
                const QKeyEvent Event(QEvent::KeyPress, Key.key(), Key.keyboardModifiers());
                QVERIFY(InvokeShortcut(Event, Keys, [&](const QString& Command) { Invoked = Command; return true; }));
                QCOMPARE(Invoked, Id);
                const auto KeyText = QKeySequence(Key).toString(QKeySequence::PortableText);
                QCOMPARE(CommandId(EffectiveShortcuts(General, {{KeyText, "hc.jobs.show"}}).value(Key)), QString("hc.jobs.show"));
                QVERIFY(!EffectiveShortcuts(General, {{KeyText, QJsonValue::Null}}).contains(Key));
            }
        }
        QVERIFY(EffectiveShortcuts({{"useBuiltInShortcuts", false}}, {}).isEmpty());
    }
    void keypadNavigationShortcuts()
    {
        const QKeyCombination Plain(Qt::ControlModifier, Qt::Key_PageDown);
        const QKeyCombination Keypad(Qt::ControlModifier | Qt::KeypadModifier, Qt::Key_PageDown);
        const QKeyEvent Event(QEvent::KeyPress, Keypad.key(), Keypad.keyboardModifiers());
        auto Keys = EffectiveShortcuts({}, {{"Ctrl+PgDown", "hc.navigate.enterFile"}});
        QString Invoked;
        const auto Invoke = [&](const QString& Id) { Invoked = Id; return true; };
        QVERIFY(InvokeShortcut(Event, Keys, Invoke)); QCOMPARE(Invoked, QString("hc.navigate.enterFile"));
        Keys[Keypad] = QLatin1String("hc.navigate.parent");
        QVERIFY(InvokeShortcut(Event, Keys, Invoke)); QCOMPARE(Invoked, QString("hc.navigate.parent"));
        Keys.remove(Keypad); Keys.remove(Plain); Invoked.clear();
        QVERIFY(!InvokeShortcut(Event, Keys, Invoke)); QVERIFY(Invoked.isEmpty());
        QVERIFY(!InvokeShortcut(Event, EffectiveShortcuts({{"useBuiltInShortcuts", false}}, {}), Invoke));
    }
    void shellMenuDefaults()
    {
        QVERIFY(!FindCommand("hc.file.shellMenu").Name.isEmpty());
        for (const auto& Preset : {QString("legacy"), QString("prototype")}) {
            const QJsonObject General{{"shortcutPreset", Preset}};
            const auto Keys = EffectiveShortcuts(General, {});
            const QKeyCombination Return(Qt::ShiftModifier, Qt::Key_Return);
            const QKeyCombination Enter(Qt::ShiftModifier | Qt::KeypadModifier, Qt::Key_Enter);
            QCOMPARE(CommandId(Keys.value(Return)), QString("hc.file.shellMenu"));
            QCOMPARE(CommandId(Keys.value(Enter)), QString("hc.file.shellMenu"));
            const auto Override = EffectiveShortcuts(General, {{"Shift+Return", "hc.file.copy"}});
            QCOMPARE(CommandId(Override.value(Return)), QString("hc.file.copy"));
            QVERIFY(!EffectiveShortcuts(General, {{"Shift+Return", QJsonValue::Null}}).contains(Return));
        }
    }
    void fileContextMenuCommands()
    {
        // 설계 261110 3절: hc.file.context → hc.file.contextMenu, TC cm_ContextMenu 는 탐색기 메뉴.
        QVERIFY(!FindCommand("hc.file.contextMenu").Name.isEmpty());
        QCOMPARE(CommandId("hc.file.context"), QString("hc.file.contextMenu"));
        QCOMPARE(CommandId("HC.FILE.CONTEXT"), QString("hc.file.contextMenu"));
        QCOMPARE(CommandId("cm_ContextMenu"), QString("hc.file.shellMenu"));
        QCOMPARE(QString(FindCommand("hc.file.context").Name), QString("hc.file.contextMenu"));
        for (const auto& Preset : {QString("legacy"), QString("prototype"), QString("product")}) {
            const auto Keys = EffectiveShortcuts({{"shortcutPreset", Preset}}, {});
            QCOMPARE(CommandId(Keys.value(QKeyCombination(Qt::Key_Menu))), QString("hc.file.contextMenu"));
            QCOMPARE(CommandId(Keys.value(QKeyCombination(Qt::ShiftModifier, Qt::Key_F10))), QString("hc.file.contextMenu"));
            QCOMPARE(CommandId(Keys.value(QKeyCombination(Qt::ShiftModifier, Qt::Key_Return))), QString("hc.file.shellMenu"));
        }
        QJsonObject Document{{"shortcuts", QJsonObject{{"Ctrl+Alt+M", "hc.file.context"}, {"Ctrl+Alt+N", "cm_ContextMenu"}}},
            {"general", QJsonObject{{"functionCommands", QJsonArray{"hc.file.context"}}, {"globalShortcuts", QJsonObject{{"hc.file.context", "Ctrl+Alt+Shift+M"}}}}}};
        hc::defaults::MigrateCommandSettings(Document);
        QCOMPARE(Document["shortcuts"].toObject()["Ctrl+Alt+M"].toString(), QString("hc.file.contextMenu"));
        QCOMPARE(Document["shortcuts"].toObject()["Ctrl+Alt+N"].toString(), QString("hc.file.shellMenu"));
        QCOMPARE(Document["general"].toObject()["functionCommands"].toArray()[0].toString(), QString("hc.file.contextMenu"));
        const auto Global = Document["general"].toObject()["globalShortcuts"].toObject();
        QVERIFY(!Global.contains("hc.file.context")); QCOMPARE(Global["hc.file.contextMenu"].toString(), QString("Ctrl+Alt+Shift+M"));
        for (const auto* Id : {"hc.clipboard.copyPath", "hc.navigate.linkTarget", "hc.file.runAsAdmin", "hc.file.openWith", "hc.file.properties", "hc.file.hash", "hc.menu.contextEdit"})
            QVERIFY2(!FindCommand(Id).Name.isEmpty(), Id);
        QCOMPARE(hc::defaults::DefaultValue("general/filePanel/rightClickMenu").toString(), QString("hc"));
    }
    void fileContextEvaluation()
    {
        // 설계 261110 5절 · 11.1절 4~5: 이름 · 속성 · 태그 · Zone → 기본 동작 · 제안 순서 · 상한 · 칩 · 가속 문자.
        using namespace hc::filecontext;
        ProbeInputs Inputs;
        Inputs.archive_ = [](const QString& Name) { return Extension(Name) == "zip" || Extension(Name) == "iso"; };
        Inputs.playable_ = [](const QString& Name) { return Extension(Name) == "flac"; };
        const auto Item = [](const QString& Name, quint32 Attributes = 0) {
            TargetItem Value; Value.name_ = Name; Value.path_ = "C:\\t\\" + Name; Value.attributes_ = Attributes; Value.directory_ = Attributes & 0x10u; Value.size_ = 10; return Value;
        };
        const auto One = [](const TargetItem& Value, Place At = Place::Local) { ContextTarget Target; Target.place_ = At; Target.items_ = {Value}; Target.totalCount_ = 1; return Target; };
        QHash<QString, QChar> Mnemonics; QStringList Unstable;
        const auto Ids = [&Mnemonics, &Unstable](const ProbeResult& Result) {
            QStringList Values;
            for (const auto& Suggestion : Result.suggestions_) {
                Values << Suggestion.commandId_;
                if (Mnemonics.contains(Suggestion.commandId_) && Mnemonics.value(Suggestion.commandId_) != Suggestion.mnemonic_) Unstable << Suggestion.commandId_;
                Mnemonics.insert(Suggestion.commandId_, Suggestion.mnemonic_);
            }
            return Values;
        };
        auto Exe = Item("setup-tool.exe"); Exe.zone_ = Probe::Ready; Exe.zoneValue_ = 3;
        auto Result = EvaluateContext(One(Exe), Inputs);
        QCOMPARE(Result.default_.kind_, DefaultKind::Run);
        QCOMPARE(Ids(Result), (QStringList{"hc.file.ads.allowInternetBlock", "hc.file.runAsAdmin"}));
        QVERIFY(Result.suggestions_.front().toolTip_.contains(QObject::tr("출처를 확인한 뒤 해제하세요")));
        QCOMPARE(Result.badges_.front().tone_, Tone::Warn);
        Exe.zoneValue_ = 2; QCOMPARE(Ids(EvaluateContext(One(Exe), Inputs)), QStringList{"hc.file.runAsAdmin"});
        Exe.zone_ = Probe::Pending; Result = EvaluateContext(One(Exe), Inputs);
        QVERIFY(Result.waiting_); QCOMPARE(Result.pending_.size(), size_t(1)); QCOMPARE(Result.pending_.front().field_, ZoneField);
        Result = EvaluateContext(One(Exe, Place::Archive), Inputs); QVERIFY(!Result.waiting_); QVERIFY(Result.pending_.empty());
        auto Cloud = Exe; Cloud.attributes_ = 0x00400000u; QVERIFY(EvaluateContext(One(Cloud), Inputs).pending_.empty());
        Result = EvaluateContext(One(Item("bundle.zip")), Inputs);
        QCOMPARE(Result.default_.kind_, DefaultKind::Archive); QCOMPARE(Ids(Result), QStringList{"hc.archive.extract"});
        QCOMPARE(Ids(EvaluateContext(One(Item("disk.iso")), Inputs)), (QStringList{"hc.archive.extract", "hc.iso.inspect"}));
        QCOMPARE(Ids(EvaluateContext(One(Item("disk.iso"), Place::Plugin), Inputs)), QStringList{});
        Result = EvaluateContext(One(Item("song.flac")), Inputs);
        QCOMPARE(Result.default_.kind_, DefaultKind::Open); QCOMPARE(Ids(Result), QStringList{"hc.audio.playPause"});
        Inputs.audioOpensInternally_ = true; Result = EvaluateContext(One(Item("song.flac")), Inputs);
        QCOMPARE(Result.default_.kind_, DefaultKind::Audio); QVERIFY(Result.suggestions_.empty()); Inputs.audioOpensInternally_ = false;
        auto Junction = Item("data", 0x10u | 0x400u); Junction.reparseTag_ = 0xA0000003u; Junction.link_ = Probe::Pending;
        Result = EvaluateContext(One(Junction), Inputs);
        QCOMPARE(Result.default_.kind_, DefaultKind::Folder); QCOMPARE(Ids(Result), QStringList{"hc.navigate.linkTarget"});
        QCOMPARE(Result.pending_.size(), size_t(1)); QCOMPARE(Result.pending_.front().field_, LinkField);
        Junction.link_ = Probe::Ready; Junction.linkTarget_ = "D:\\data"; Result = EvaluateContext(One(Junction), Inputs);
        QVERIFY(Result.pending_.empty()); QVERIFY(Result.badges_.front().text_.endsWith("D:\\data"));
        QCOMPARE(LinkKindOf(0x400u, 0xA000000Cu, "x"), LinkKind::Symlink);
        QCOMPARE(LinkKindOf(0, 0, "a.LNK"), LinkKind::Shortcut);
        QCOMPARE(LinkKindOf(0x400u, 0x9000001Au, "cloud.txt"), LinkKind::None);
        auto Search = One(Item("hit.txt")); Search.searchResults_ = true;
        QCOMPARE(Ids(EvaluateContext(Search, Inputs)), QStringList{"hc.search.openLocation"});
        ContextTarget Many; Many.totalCount_ = 3;
        for (const auto* Name : {"a.exe", "b.txt", "c.txt"}) { auto Value = Item(Name); Value.zone_ = Probe::Ready; Value.zoneValue_ = Name[0] == 'c' ? 0u : 3u; Many.items_.push_back(Value); }
        Inputs.compareAvailable_ = true; Result = EvaluateContext(Many, Inputs);
        QCOMPARE(Ids(Result), (QStringList{"hc.file.ads.allowInternetBlock", "hc.file.compare"}));
        QVERIFY(Result.suggestions_.front().label_.contains(QObject::tr(" (%1개 중 %2개)").arg(3).arg(2)));
        // 후보가 다섯이면 우선순위가 가장 낮은 관리자 권한 실행이 빠진다(5.3절).
        auto Linked = Item("tool.exe", 0x400u); Linked.reparseTag_ = 0xA000000Cu; Linked.zone_ = Probe::Ready; Linked.zoneValue_ = 3;
        auto Five = One(Linked); Five.searchResults_ = true; Result = EvaluateContext(Five, Inputs);
        QCOMPARE(Ids(Result), (QStringList{"hc.file.ads.allowInternetBlock", "hc.navigate.linkTarget", "hc.file.compare", "hc.search.openLocation"}));
        auto All = Many; All.selectAll_ = true; Result = EvaluateContext(All, Inputs);
        QVERIFY(Result.suggestions_.empty()); QVERIFY(Result.pending_.empty()); QVERIFY(!Result.default_.label_.isEmpty());
        // 만화 정보: CBZ는 바로, ZIP · 폴더는 안을 확인한 뒤에 제안한다.
        Inputs.compareAvailable_ = false; Inputs.archive_ = [](const QString& Name) { return Extension(Name) == "cbz" || Extension(Name) == "zip"; };
        auto Book = Item("a 01.cbz"); Book.comic_ = Probe::Pending; Book.comicByName_ = true; Result = EvaluateContext(One(Book), Inputs);
        QCOMPARE(Ids(Result), (QStringList{"hc.comic.edit", "hc.archive.extract"})); QVERIFY(Result.waiting_); QCOMPARE(Result.pending_.front().field_, ComicField); QCOMPARE(Result.comics_, 1);
        Book.comic_ = Probe::Ready; Book.comicPages_ = 188; Result = EvaluateContext(One(Book), Inputs, QLocale::c()); QVERIFY(!Result.waiting_); QCOMPARE(Result.badges_.front().text_, QObject::tr("만화 %1쪽").arg(188)); QCOMPARE(Result.comicMissing_, 1);
        const auto Fresh = Result.comicLabel_; Book.comicInfo_ = true; QVERIFY(EvaluateContext(One(Book), Inputs).comicLabel_ != Fresh); Book.comicWritable_ = false; QCOMPARE(EvaluateContext(One(Book), Inputs).badges_.size(), size_t(3));
        auto Zip = Item("a.zip"); Zip.comic_ = Probe::Pending; Result = EvaluateContext(One(Zip), Inputs); QCOMPARE(Ids(Result), QStringList{"hc.archive.extract"}); QVERIFY(Result.waiting_);
        Zip.comic_ = Probe::Ready; QCOMPARE(EvaluateContext(One(Zip), Inputs).comics_, 0); Zip.comicPages_ = 20; QCOMPARE(EvaluateContext(One(Zip), Inputs).comics_, 1);
        // 폴더 확인은 자리 표시를 띄우지 않고, 압축 안이나 플러그인 위치에서는 제안하지 않는다.
        auto Folder = Item("pages", 0x10u); Folder.comic_ = Probe::Pending; Result = EvaluateContext(One(Folder), Inputs); QVERIFY(!Result.waiting_); QCOMPARE(Result.pending_.size(), size_t(1));
        // 만화 파일이 든 폴더는 작품별로 찾는 창을 제안한다. 이미지가 든 폴더는 그 폴더가 책이다.
        Folder.comic_ = Probe::Ready; Folder.comicBooks_ = 12; Folder.comicBookInfos_ = 3; Result = EvaluateContext(One(Folder), Inputs); QCOMPARE(Ids(Result), QStringList{"hc.comic.find"}); QCOMPARE(Result.comicBooks_, 12); QVERIFY(Result.comicLabel_.contains("12")); QCOMPARE(Result.badges_.size(), size_t(2));
        Folder.comicBooks_ = 0; Folder.comicPages_ = 42; Result = EvaluateContext(One(Folder), Inputs); QCOMPARE(Ids(Result), QStringList{"hc.comic.edit"}); QCOMPARE(Result.comicBooks_, 0);
        QCOMPARE(EvaluateContext(One(Book, Place::Archive), Inputs).comics_, 0); Inputs.archive_ = [](const QString& Name) { return Extension(Name) == "zip" || Extension(Name) == "iso"; }; Inputs.compareAvailable_ = true;
        ContextTarget Background; Background.background_ = true; Background.folder_ = "C:\\t";
        QVERIFY(EvaluateContext(Background, Inputs).suggestions_.empty());
        QCOMPARE(DescribeTarget(Background).title_, QString("C:\\t"));
        QCOMPARE(DescribeTarget(One(Item("a.txt"))).title_, QString("a.txt"));
        QCOMPARE(DescribeTarget(Many).title_, QObject::tr("%1개 항목").arg(QLocale().toString(3)));
        // 가속 문자: 제안끼리, 그리고 고정 영역(4.4절)과 겹치지 않는다.
        const QString Fixed = "OVETCPYMRLZDHAIX";
        QSet<QChar> Seen;
        // 만화 정보 두 항목은 둘 중 하나만 나오므로 글자가 같다.
        QCOMPARE(Mnemonics.take("hc.comic.find"), Mnemonics.value("hc.comic.edit"));
        for (auto It = Mnemonics.cbegin(); It != Mnemonics.cend(); ++It) {
            QVERIFY2(!Fixed.contains(It.value()), qPrintable(It.key()));
            QVERIFY2(!Seen.contains(It.value()), qPrintable(It.key())); Seen.insert(It.value());
        }
        QCOMPARE(Mnemonics.size(), 9); QVERIFY2(Unstable.isEmpty(), qPrintable(Unstable.join(", ")));
        // contextMenu.json 의 when 조건(10절 P2).
        const auto Text = One(Item("a.txt"));
        QVERIFY(MatchesWhen({}, Text));
        QVERIFY(MatchesWhen(QJsonObject{{"extensions", QJsonArray{"TXT"}}, {"count", "single"}}, Text));
        QVERIFY(!MatchesWhen(QJsonObject{{"extensions", QJsonArray{"md"}}}, Text));
        QVERIFY(!MatchesWhen(QJsonObject{{"kinds", QJsonArray{"folder"}}}, Text));
        QVERIFY(!MatchesWhen(QJsonObject{{"count", "multiple"}}, Text));
        QVERIFY(!MatchesWhen(QJsonObject{{"count", "sometimes"}}, Text));
        QVERIFY(!MatchesWhen(QJsonObject{{"locations", QJsonArray{"smb"}}}, Text));
        QVERIFY(MatchesWhen(QJsonObject{{"locations", QJsonArray{"search"}}}, Search));
        QVERIFY(!MatchesWhen({}, Background));
        QVERIFY(MatchesWhen(QJsonObject{{"kinds", QJsonArray{"background"}}}, Background));
    }
    void renameSelectionAndDefaults()
    {
        for (const auto& Preset : hc::defaults::ShortcutPresetIds()) {
            const auto Shortcuts = EffectiveShortcuts({{"shortcutPreset", Preset}}, {});
            QCOMPARE(CommandId(Shortcuts.value(QKeyCombination(Qt::Key_F2))), QString("hc.file.rename"));
        }
        QCOMPARE(hc::defaults::Options()["renameInDialog"].toBool(), false);
        QCOMPARE(hc::defaults::Options(true)["renameInDialog"].toBool(), true);
        QCOMPARE(hc::defaults::Options()["renameSelectExtension"].toBool(), false);
        QLineEdit Input;
        const QList<QPair<QString, QString>> Names{{"report.tar.gz", "report.tar"}, {"이름.자료.txt", "이름.자료"}, {"README", "README"}, {".gitignore", ".gitignore"}};
        for (const auto& [Name, Stem] : Names) {
            Input.setText(Name); SelectRenameText(&Input, true); QCOMPARE(Input.selectedText(), Name);
            SelectRenameText(&Input, false);
            QCOMPARE(Input.selectedText(), Stem);
        }
    }
    void productCatalogAndPalettes()
    {
        const auto Aliases = hc::defaults::CommandAliases(); QSet<QString> Ids;
        for (const auto& Command : hc::defaults::Commands()) {
            const auto Id = CommandId(Command.Name); QVERIFY(Id.startsWith("hc."));
            QVERIFY(!FindCommand(Id).Name.isEmpty()); Ids.insert(Id);
            QVERIFY(QString(Command.Name).startsWith("hc."));
            QCOMPARE(QString(Command.Name), Id);
        }
        for (auto It = Aliases.cbegin(); It != Aliases.cend(); ++It) QVERIFY(Ids.contains(It.value()));
        QVERIFY(Ids.contains("hc.app.exit")); QVERIFY(Ids.contains("hc.iso.create"));
        const auto Extra = EffectiveShortcuts({}, {{"Alt+X", "hc.app.exit"}});
        QCOMPARE(CommandId(Extra.value(QKeyCombination(Qt::AltModifier, Qt::Key_X))), QString("hc.app.exit"));
        QSet<QString> BusIds;
        for (const auto& Command : hc::defaults::BusCommands()) {
            const auto Id = QString::fromStdString(Command.id_); QVERIFY(!BusIds.contains(Id)); BusIds.insert(Id);
        }
        QVERIFY(BusIds.contains("hc.file.copy")); QVERIFY(BusIds.contains("hc.viewer.close")); QVERIFY(BusIds.contains("hc.viewer.followSelection"));
        // 미리 보기 도구 줄의 세 명령은 모든 단축키 묶음에서 Ctrl+Alt+F10 · F11 · F12
        for (const auto& Preset : {QString("legacy"), QString("prototype"), QString("product")}) {
            const auto Keys = EffectiveShortcuts({{"shortcutPreset", Preset}}, {});
            QCOMPARE(CommandId(Keys.value(QKeyCombination(Qt::ControlModifier | Qt::AltModifier, Qt::Key_F10))), QString("hc.viewer.close"));
            QCOMPARE(CommandId(Keys.value(QKeyCombination(Qt::ControlModifier | Qt::AltModifier, Qt::Key_F11))), QString("hc.viewer.followSelection"));
            QCOMPARE(CommandId(Keys.value(QKeyCombination(Qt::ControlModifier | Qt::AltModifier, Qt::Key_F12))), QString("hc.viewer.returnFocus"));
            // 단독 모드 · 전체 화면 · 패널 위치 교환도 묶음과 상관없이 같은 키다.
            QCOMPARE(CommandId(Keys.value(QKeyCombination(Qt::Key_F11))), QString("hc.panel.toggleSolo"));
            QCOMPARE(CommandId(Keys.value(QKeyCombination(Qt::ControlModifier | Qt::AltModifier, Qt::Key_F9))), QString("hc.panel.toggleSolo"));
            QCOMPARE(CommandId(Keys.value(QKeyCombination(Qt::ControlModifier | Qt::AltModifier, Qt::Key_F8))), QString("hc.viewer.fullscreen"));
            QCOMPARE(CommandId(Keys.value(QKeyCombination(Qt::ControlModifier | Qt::AltModifier, Qt::Key_Slash))), QString("hc.panel.swapPosition"));
        }
        QVERIFY(hc::settings::FileColorRules::Validate(hc::defaults::FileGroups()).isEmpty());
        const QJsonObject Examples{{"version", 2}, {"mode", "first"}, {"groups", hc::defaults::ExampleFileGroups()}};
        QVERIFY2(hc::settings::FileColorRules::Validate(Examples).isEmpty(), qPrintable(hc::settings::FileColorRules::Validate(Examples)));
        hc::settings::FileColorRules Rules; Rules.Load(Examples);
        const auto Light = Rules.Evaluate({"notes.txt", 0, 12, false});
        const auto Dark = Rules.Evaluate({"notes.txt", 0, 12, true});
        QVERIFY(Light.matched_ && Dark.matched_); QVERIFY(Light.foreground_.isValid() && Dark.foreground_.isValid());
        QVERIFY(Light.foreground_ != Dark.foreground_);
    }
    void defaultFileGroups()
    {
        using hc::settings::FileColorRules;
        const auto Fresh = hc::defaults::FileGroups(), Existing = hc::defaults::FileGroups(true);
        QVERIFY2(FileColorRules::Validate(Fresh).isEmpty(), qPrintable(FileColorRules::Validate(Fresh)));
        QCOMPARE(Fresh["mode"].toString(), QString("merge")); QCOMPARE(Fresh["groups"].toArray().size(), 29);
        QVERIFY(Existing["groups"].toArray().isEmpty());
        QCOMPARE(hc::defaults::Settings()["options"].toObject()["fileColorRules"].toObject(), Fresh);
        QCOMPARE(hc::defaults::Settings(true)["options"].toObject()["fileColorRules"].toObject(), Existing);
        QHash<QString, QString> Owners;
        for (const auto Value : Fresh["groups"].toArray()) {
            const auto G = Value.toObject(); QVERIFY(G["id"].toString().startsWith("default."));
            QCOMPARE(G["autoDark"].toBool(), G["id"] == "default.internet");
            for (const auto C : G["conditions"].toArray()) if (C.toObject()["type"] == "extension")
                for (const auto& Ext : FileColorRules::Extensions(C.toObject()["value"].toString())) {
                    QVERIFY2(!Owners.contains(Ext), qPrintable(Ext + ": " + Owners.value(Ext) + " / " + G["name"].toString()));
                    Owners.insert(Ext, G["name"].toString());
                }
        }
        QCOMPARE(Owners.size(), 444);
        QVERIFY(Owners.contains("tak"));
        FileColorRules Rules; QVERIFY(Rules.Load(Fresh).isEmpty());
        const auto Style = [&](const QString& Name, quint32 Attributes = 0, quint64 Size = 1, bool Dark = false) {
            hc::settings::FileRuleInput Input{Name, Attributes, Size, Dark};
            Input.fields_.append(hc::columns::CellValue::Missing(hc::columns::ValueState::Empty));
            return Rules.Evaluate(Input);
        };
        QCOMPARE(Rules.RequiredFields(), QStringList{"file.alternateDataStream.zone"});
        hc::settings::FileRuleInput Internet{"download.txt", 0, 1, false};
        Internet.fields_.append(hc::columns::CellValue::Ready(quint64(3)));
        QCOMPARE(Rules.Evaluate(Internet).font_.value("border").toString(), QString("dash"));
        Internet.fields_[0] = hc::columns::CellValue::Ready(quint64(2));
        QVERIFY(!Rules.Evaluate(Internet).font_.contains("border"));
        const auto Disguised = Style("report.pdf.exe");
        QCOMPARE(Disguised.foreground_, QColor("#B8231A")); QCOMPARE(Disguised.background_, QColor("#FBE9E7")); QVERIFY(Disguised.font_.value("bold").toBool());
        QCOMPARE(Style(QString("photo") + QChar(0x202E) + "gpj.exe", 0, 1, true).background_, QColor("#3A1E1B"));
        QCOMPARE(Style(QString("left-") + QChar(0x05D0) + ".txt").foreground_, QColor("#B8231A"));
        QCOMPARE(Style("setup.exe").foreground_, QColor("#18793A")); QCOMPARE(Style("setup.exe", 0, 1, true).foreground_, QColor("#56D364"));
        QCOMPARE(Style("src", 0x10).foreground_, QColor("#C42B1C")); QCOMPARE(Style("src", 0x10 | 0x2).foreground_, QColor("#6C6961"));
        const auto Large = Style("movie.mkv", 0, 2ull << 30);
        QCOMPARE(Large.foreground_, QColor("#00706A")); QCOMPARE(Large.background_, QColor("#FBEAE6"));
        QCOMPARE(Style("CMakeLists.txt").foreground_, QColor("#1D5BC7")); QCOMPARE(Style(".gitignore").foreground_, QColor("#00639A"));
        QCOMPARE(Style("id_ed25519").foreground_, QColor("#8F4A05")); QVERIFY(Style("~$report.docx").font_.value("italic").toBool());
        QVERIFY(Style(QString("한글.txt").normalized(QString::NormalizationForm_D)).font_.value("underline").toBool());
        QVERIFY(!Style("model.stl").matched_);
    }
    void internetBlockRemovalPreservesOtherData()
    {
        QTemporaryDir Directory; QVERIFY(Directory.isValid());
        const auto Path = Directory.filePath("download.txt");
        QVERIFY(Write(Path, "original body"));
        QVERIFY(Write(Path + ":Zone.Identifier", "[ZoneTransfer]\r\nZoneId=3\r\n"));
        QVERIFY(Write(Path + ":note", "keep"));
        bool Changed = false;
        QCOMPARE(hc::files::RemoveInternetBlock(Path, Changed), DWORD(ERROR_SUCCESS));
        QVERIFY(Changed);
        QFile Marker(Path + ":Zone.Identifier"); QVERIFY(!Marker.open(QIODevice::ReadOnly));
        QFile Body(Path); QVERIFY(Body.open(QIODevice::ReadOnly)); QCOMPARE(Body.readAll(), QByteArray("original body"));
        QFile Note(Path + ":note"); QVERIFY(Note.open(QIODevice::ReadOnly)); QCOMPARE(Note.readAll(), QByteArray("keep"));
        QCOMPARE(hc::files::RemoveInternetBlock(Path, Changed), DWORD(ERROR_SUCCESS)); QVERIFY(!Changed);
        QVERIFY(hc::files::RemoveInternetBlock(Directory.filePath("missing.txt"), Changed) != ERROR_SUCCESS);
        QVERIFY(!Changed);
    }
    void shortFunctionCaptionsKeepCommandIdentity()
    {
        const auto Ids = FunctionCommands({});
        const QStringList Expected{"이름 변경", "보기", "편집", "복사", "이동", "새 폴더", "삭제", "새 파일", "다중 이름 변경"};
        for (int Slot = 0; Slot < Ids.size(); ++Slot) QCOMPARE(FunctionCaption({}, Slot, Ids[Slot], "full label"), Expected[Slot]);
        QCOMPARE(FunctionCaption({}, 0, "hc.navigate.refresh", "새로 고침"), QString("새로 고침"));
        const QJsonObject Custom{{"functionCaptions", QJsonArray{"내 문구", "", 42}}};
        QCOMPARE(FunctionCaption(Custom, 0, Ids[0], "full"), QString("내 문구"));
        QCOMPARE(FunctionCaption(Custom, 1, Ids[1], "full"), QString("보기"));
        QCOMPARE(FunctionCaption(Custom, 2, Ids[2], "full"), QString("편집"));
        QAction Command("내장 뷰어로 열기"); Command.setProperty("hc.baseLabel", "내장 뷰어로 열기");
        fm::ui::FunctionKeyBar Bar; auto* Button = Bar.addKey({}, "보기"); BindFunctionButton(Button, &Command);
        Command.setProperty("hc.keyLabel", "Ctrl+Alt+V"); Command.setToolTip("내장 뷰어로 열기 (Ctrl+Alt+V)");
        QCOMPARE(Button->text(), QString("보기")); QCOMPARE(Button->keys(), QString("Ctrl+Alt+V"));
        QVERIFY(Button->accessibleName().contains("내장 뷰어로 열기")); QVERIFY(Button->accessibleName().contains("Ctrl+Alt+V"));
        SetFunctionCaption(Button, &Command, "내 보기"); QCOMPARE(Button->text(), QString("내 보기"));
        QVERIFY(Button->accessibleName().contains("내장 뷰어로 열기"));
        int Runs = 0; connect(&Command, &QAction::triggered, &Bar, [&] { ++Runs; }); Button->click(); QCOMPARE(Runs, 1);
        Command.setEnabled(false); QVERIFY(!Button->isEnabled()); QCOMPARE(Button->text(), QString("내 보기"));
    }
    void presetsAndAliases()
    {
        QTemporaryDir NewDirectory, OldDirectory;
        hc::settings::Repository New(NewDirectory.path());
        QVERIFY(!New.Editing()); QVERIFY(!New.Exists());
        const auto General = New.Read(hc::settings::Section::General).toObject();
        QCOMPARE(General["shortcutPreset"].toString(), "product");
        const auto Values = EffectiveShortcuts(General, {});
        const QMap<QString, QString> Requested{{"Ctrl+C", "hc.file.copy"}, {"F2", "hc.file.rename"},
            {"Ctrl+R", "hc.file.rename"}, {"Ctrl+M", "hc.file.move"}, {"Ctrl+Alt+R", "hc.file.batchRename"},
            {"Ctrl+K", "hc.file.mkdir"}, {"Ctrl+A", "hc.archive.create"}, {"Ctrl+X", "hc.archive.extract"},
            {"Ctrl+Alt+B", "hc.file.ads.allowInternetBlock"}};
        for (auto It = Requested.cbegin(); It != Requested.cend(); ++It)
            QCOMPARE(CommandId(Values.value(QKeySequence::fromString(It.key(), QKeySequence::PortableText)[0])), It.value());
        QCOMPARE(CommandId(Values.value(QKeyCombination(Qt::Key_F5))), "hc.navigate.refresh");
        const auto Prototype = EffectiveShortcuts({{"shortcutPreset", "prototype"}}, {});
        QCOMPARE(CommandId(Prototype.value(QKeyCombination(Qt::Key_F6))), "hc.file.move");
        QCOMPARE(CommandId(Prototype.value(QKeyCombination(Qt::Key_F7))), "hc.file.mkdir");
        QCOMPARE(CommandId(Prototype.value(QKeyCombination(Qt::Key_F8))), "hc.file.delete");
        QCOMPARE(CommandKeys(Prototype, "hc.file.batchRename").first().toString(QKeySequence::PortableText), "Ctrl+M");
        const auto UserKeys = EffectiveShortcuts(General, {{"Ctrl+C", QJsonValue::Null}, {"Ctrl+M", "hc.file.batchRename"}});
        QVERIFY(!UserKeys.contains(QKeySequence("Ctrl+C")[0]));
        QCOMPARE(CommandId(UserKeys.value(QKeySequence("Ctrl+M")[0])), QString("hc.file.batchRename"));
        QCOMPARE(CommandId(Values.value(QKeyCombination(Qt::ControlModifier, Qt::Key_F5))), "hc.navigate.forceRefresh");
        const auto RefreshKeys = EffectiveShortcuts(General, {{"Ctrl+R", "hc.file.rename"}, {"F5", "hc.navigate.refresh"}, {"Shift+F5", "hc.navigate.forceRefresh"}});
        QCOMPARE(CommandId(RefreshKeys.value(QKeyCombination(Qt::ControlModifier, Qt::Key_R))), "hc.file.rename");
        QCOMPARE(CommandId(RefreshKeys.value(QKeyCombination(Qt::Key_F5))), "hc.navigate.refresh");
        QCOMPARE(CommandId(RefreshKeys.value(QKeyCombination(Qt::ShiftModifier, Qt::Key_F5))), "hc.navigate.forceRefresh");
        QVERIFY(!FindCommand("hc.navigate.forceRefresh").Name.isEmpty());
        auto OldDefaults = hc::settings::Defaults(); auto OldGeneral = OldDefaults["general"].toObject();
        OldGeneral.remove("shortcutPreset"); OldDefaults["general"] = OldGeneral;
        QVERIFY(Write(QDir(OldDirectory.path()).filePath("settings.json"), QJsonDocument(OldDefaults).toJson()));
        hc::settings::Repository Old(OldDirectory.path());
        QCOMPARE(CommandId(EffectiveShortcuts(Old.Read(hc::settings::Section::General).toObject(), {}).value(QKeyCombination(Qt::Key_F5))), "hc.navigate.refresh");
        const QJsonObject Overrides{{"F5", "cm_RereadSource"}, {"Ctrl+Alt+C", "hc.file.copy"}, {"F8", QJsonValue::Null}};
        const auto Custom = EffectiveShortcuts(General, Overrides);
        QCOMPARE(CommandId(Custom.value(QKeyCombination(Qt::Key_F5))), "hc.navigate.refresh");
        QVERIFY(CommandKeys(Custom, "cm_CopyOtherPanel").contains(QKeySequence("Ctrl+Alt+C")));
        QVERIFY(!Custom.contains(QKeyCombination(Qt::Key_F8)));
        QCOMPARE(FindCommand("HC.FILE.COPY").Name, QLatin1String("hc.file.copy"));
        QCOMPARE(CommandId("cm_MultiRenameFiles"), "hc.file.batchRename");
    }
    void storedCommandIdsMigrateAndPersist()
    {
        QTemporaryDir Directory;
        const auto Path = QDir(Directory.path()).filePath("settings.json");
        auto Document = hc::settings::Defaults();
        auto General = Document["general"].toObject();
        auto Functions = QJsonArray::fromStringList(hc::defaults::FunctionCommands());
        Functions[0] = "cm_RenameSingleFile"; Functions[1] = "CM_LIST";
        General["functionCommands"] = Functions; General["functionCaptions"] = QJsonArray{"내 이름 변경"};
        General["shortcutPreset"] = "legacy"; Document["general"] = General;
        QJsonObject Shortcuts{{"F5", "cm_RereadSource"}, {"F8", QJsonValue::Null}, {"Alt+X", "extension.custom"}};
        const auto Aliases = hc::defaults::CommandAliases();
        for (auto It = Aliases.cbegin(); It != Aliases.cend(); ++It) Shortcuts["stored." + It.key()] = It.key();
        Document["shortcuts"] = Shortcuts;
        const auto Original = QJsonDocument(Document).toJson();
        QVERIFY(Write(Path, Original));
        hc::settings::Repository Settings(Directory.path());
        const auto Migrated = Settings.Read(hc::settings::Section::Shortcuts).toObject();
        for (auto It = Aliases.cbegin(); It != Aliases.cend(); ++It) {
            QCOMPARE(Migrated["stored." + It.key()].toString(), It.value());
            QCOMPARE(QString(FindCommand(It.key()).Name), It.value());
        }
        QCOMPARE(Migrated["F5"].toString(), QString("hc.navigate.refresh"));
        QVERIFY(Migrated["F8"].isNull()); QCOMPARE(Migrated["Alt+X"].toString(), QString("extension.custom"));
        const auto NewGeneral = Settings.Read(hc::settings::Section::General).toObject();
        QCOMPARE(NewGeneral["functionCommands"].toArray()[0].toString(), QString("hc.file.rename"));
        QCOMPARE(NewGeneral["functionCommands"].toArray()[1].toString(), QString("hc.viewer.open"));
        QCOMPARE(NewGeneral["functionCaptions"], General["functionCaptions"]);
        QCOMPARE(NewGeneral["shortcutPreset"].toString(), QString("legacy"));
        QFile File(Path); QVERIFY(File.open(QIODevice::ReadOnly)); QCOMPARE(File.readAll(), Original); File.close();
        QVERIFY(Settings.Commit());
        // The legacy settings.json is migrated into HyperCommander.json and kept unchanged.
        QVERIFY(File.open(QIODevice::ReadOnly)); QCOMPARE(File.readAll(), Original); File.close();
        File.setFileName(Settings.FileName()); QVERIFY(File.open(QIODevice::ReadOnly));
        const auto Saved = QJsonDocument::fromJson(File.readAll()).object(); File.close();
        QCOMPARE(Saved["shortcuts"].toObject(), Migrated);
        QVERIFY(Settings.Put(hc::settings::Section::Shortcuts, QJsonObject{{"F5", "cm_RereadSource"}, {"F8", QJsonValue::Null}}));
        QCOMPARE(Settings.Read(hc::settings::Section::Shortcuts).toObject()["F5"].toString(), QString("hc.navigate.refresh"));
        Settings.Reload();
        QCOMPARE(Settings.Read(hc::settings::Section::Shortcuts).toObject()["F5"].toString(), QString("hc.navigate.refresh"));
        const auto Keys = EffectiveShortcuts(NewGeneral, Migrated);
        QCOMPARE(QString(Keys.value(QKeyCombination(Qt::Key_F5))), QString("hc.navigate.refresh"));
        QVERIFY(!Keys.contains(QKeyCombination(Qt::Key_F8)));
        for (auto It = Keys.cbegin(); It != Keys.cend(); ++It) QVERIFY(QString(It.value()).startsWith("hc."));
    }
    void archiveDefaultsAndOverrides()
    {
        QCOMPARE(CommandId("cm_PackFiles"), QString("hc.archive.create")); QCOMPARE(CommandId("cm_UnpackFiles"), QString("hc.archive.extract"));
        QCOMPARE(CommandId("cm_EnterFile"), QString("hc.navigate.enterFile"));
        for (const auto& Preset : {"legacy", "prototype"}) {
            const auto Keys = EffectiveShortcuts({{"shortcutPreset", Preset}}, {});
            QCOMPARE(CommandId(Keys.value(QKeyCombination(Qt::ControlModifier,Qt::Key_A))), QString("hc.archive.create"));
            QCOMPARE(CommandId(Keys.value(QKeyCombination(Qt::ControlModifier,Qt::Key_X))), QString("hc.archive.extract"));
            QCOMPARE(CommandId(Keys.value(QKeyCombination(Qt::ControlModifier,Qt::Key_PageDown))), QString("hc.navigate.enterFile"));
        }
        const auto Custom = EffectiveShortcuts({}, {{"Ctrl+A", "hc.file.copy"}, {"Ctrl+X", QJsonValue::Null}, {"Alt+X", "hc.archive.extract"}});
        QCOMPARE(CommandId(Custom.value(QKeyCombination(Qt::ControlModifier, Qt::Key_A))), QString("hc.file.copy"));
        QVERIFY(!Custom.contains(QKeyCombination(Qt::ControlModifier, Qt::Key_X)));
        QCOMPARE(CommandId(Custom.value(QKeyCombination(Qt::AltModifier, Qt::Key_X))), QString("hc.archive.extract"));
    }
    void validation_data()
    {
        QTest::addColumn<QByteArray>("bytes"); QTest::addColumn<QString>("error");
        QTest::newRow("malformed") << QByteArray("{") << QString("json-byte");
        auto Root = QJsonDocument::fromJson(MenuBytes()).object(); auto Menus = Root["menus"].toArray();
        auto File = Menus[0].toObject(); auto Items = File["items"].toArray(); Items.append(Items[0]);
        File["items"] = Items; Menus[0] = File; Root["menus"] = Menus;
        QTest::newRow("duplicate") << QJsonDocument(Root).toJson() << QString("duplicate-id");
        Root = QJsonDocument::fromJson(MenuBytes()).object(); Menus = Root["menus"].toArray();
        auto Other = Menus[0].toObject(); Other["id"] = "other"; Other["items"] = QJsonArray{}; Menus.append(Other); Root["menus"] = Menus;
        QTest::newRow("mnemonic") << QJsonDocument(Root).toJson() << QString("duplicate-mnemonic");
        QTest::newRow("size") << QByteArray(1024 * 1024 + 1, ' ') << QString("document-too-large");
        Root = QJsonDocument::fromJson(MenuBytes()).object(); Root["schemaVersion"] = 2;
        QTest::newRow("schema") << QJsonDocument(Root).toJson() << QString("invalid-root");
        Root = QJsonDocument::fromJson(MenuBytes()).object(); Menus = Root["menus"].toArray(); File = Menus[0].toObject();
        Items = QJsonArray{}; for (int Index = 0; Index < 512; ++Index) Items.append(QJsonObject{{"type", "separator"}});
        File["items"] = Items; Menus[0] = File; Root["menus"] = Menus;
        QTest::newRow("count") << QJsonDocument(Root).toJson() << QString("item-limit");
        QJsonObject Deep{{"id", "deep5"}, {"label", "deep"}, {"items", QJsonArray{}}};
        for (int Index = 4; Index >= 0; --Index) Deep = QJsonObject{{"id", QString("deep%1").arg(Index)}, {"label", "deep"}, {"items", QJsonArray{Deep}}};
        QTest::newRow("depth") << QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"menus", QJsonArray{Deep}}}).toJson() << QString("depth-limit");
    }
    void validation()
    {
        QFETCH(QByteArray, bytes); QFETCH(QString, error);
        const auto Result = MenuDefinition::Parse(bytes, {"hc.file.copy"}, {"automation"});
        QVERIFY2(Result.error_.contains(error), qPrintable(Result.error_)); QVERIFY(Result.menus_.isEmpty());
    }
    void translatesStockMenuAndPreservesUserLabels()
    {
        class Translator final : public QTranslator {
        public:
            bool isEmpty() const override { return false; }
            QString translate(const char* Context, const char* Source, const char*, int) const override
            {
                if (qstrcmp(Context, "UserMenu") != 0) return {};
                if (qstrcmp(Source, "파일(&F)") == 0) return "&File";
                if (qstrcmp(Source, "복사") == 0) return "Copy";
                if (qstrcmp(Source, "보기") == 0) return "View";
                return {};
            }
        } Language;
        QVERIFY(QCoreApplication::installTranslator(&Language));
        QTemporaryDir Directory;
        const auto Path = QDir(Directory.path()).filePath("menu-bar.json");
        QMenuBar Bar;
        QAction Copy(&Bar);
        QMenu Scripts(&Bar);
        UserMenu Menu(&Bar, Path, MenuBytes(), {{"hc.file.copy", &Copy}}, {{"automation", &Scripts}});
        QVERIFY(Menu.Reload());
        QCOMPARE(Bar.actions().first()->text(), "&File");
        QCOMPARE(Bar.actions().first()->menu()->actions().first()->text(), "Copy");
        const auto Edited = MenuBytes("hc.file.copy", "보기");
        QVERIFY(Write(Path, Edited));
        QVERIFY(Menu.Reload());
        QCOMPARE(Bar.actions().first()->menu()->actions().first()->text(), QStringLiteral("보기"));
        QFile Saved(Path);
        QVERIFY(Saved.open(QIODevice::ReadOnly));
        QCOMPARE(Saved.readAll(), Edited);
    }
    void reloadAndButtonDispatch()
    {
        QTemporaryDir Directory; const auto Path = QDir(Directory.path()).filePath("menu-bar.json");
        QMenuBar Bar; QAction Copy("복사", &Bar); QMenu Scripts("자동화", &Bar);
        int Executions = 0; connect(&Copy, &QAction::triggered, &Bar, [&] { ++Executions; });
        UserMenu Menu(&Bar, Path, MenuBytes(), {{"hc.file.copy", &Copy}}, {{"automation", &Scripts}});
        QVERIFY(Menu.Reload()); QVERIFY(QFileInfo::exists(Path));
        QVERIFY(Write(Path, MenuBytes("cm_CopyOtherPanel", "사용자 복사")));
        for (int Index = 0; Index < 3; ++Index) QVERIFY(Menu.Reload());
        auto* Proxy = Bar.actions()[0]->menu()->actions()[0];
        QCOMPARE(Proxy->text(), "사용자 복사"); Proxy->trigger(); QCOMPARE(Executions, 1);
        QVERIFY(Bar.actions()[0]->menu()->actions().contains(Scripts.menuAction()));
        fm::ui::FunctionKeyBar Buttons; auto* Button = Buttons.addKey({}, "복사"); BindFunctionButton(Button, &Copy);
        Copy.setProperty("hc.keyLabel", "Ctrl+Alt+C"); Copy.setText("복사\tCtrl+Alt+C");
        QCOMPARE(Button->keys(), "Ctrl+Alt+C"); QCOMPARE(Proxy->text(), "사용자 복사\tCtrl+Alt+C");
        Button->click(); QCOMPARE(Executions, 2);
        Copy.setProperty("hc.keyLabel", ""); Copy.setText("복사"); QCOMPARE(Button->keys(), "");
        Button->click(); QCOMPARE(Executions, 3);
        Copy.setEnabled(false); QVERIFY(!Proxy->isEnabled()); QVERIFY(!Button->isEnabled());
        const auto Before = Bar.actions()[0];
        QVERIFY(Write(Path, "{invalid")); QVERIFY(!Menu.Reload()); QCOMPARE(Bar.actions()[0], Before);
        QFile Bad(Path); QVERIFY(Bad.open(QIODevice::ReadOnly)); QCOMPARE(Bad.readAll(), "{invalid"); Bad.close();
        QVERIFY(Write(Path, MenuBytes("hc.plugin.missing"))); QVERIFY(Menu.Reload());
        QVERIFY(!Bar.actions()[0]->menu()->actions()[0]->isEnabled());
    }
    void targetDestroyed()
    {
        QTemporaryDir Directory; QMenuBar Bar; QMenu Scripts("자동화", &Bar);
        auto* Command = new QAction("복사", &Bar);
        UserMenu Menu(&Bar, QDir(Directory.path()).filePath("menu-bar.json"), MenuBytes(), {{"hc.file.copy", Command}}, {{"automation", &Scripts}});
        QVERIFY(Menu.Reload()); auto* Proxy = Bar.actions()[0]->menu()->actions()[0];
        fm::ui::FunctionKeyBar Buttons; auto* Button = Buttons.addKey({}, "복사"); BindFunctionButton(Button, Command);
        delete Command; QVERIFY(!Proxy->isEnabled()); QVERIFY(!Button->isEnabled());
    }
    void keyboardUsesSameCommand()
    {
        class List : public QWidget {
        public:
            TyMapShortcutToCMDStr keys_;
            std::function<bool(const QString&)> invoke_;
        protected:
            void keyPressEvent(QKeyEvent* Event) override {
                if (InvokeShortcut(*Event, keys_, invoke_)) Event->accept(); else QWidget::keyPressEvent(Event);
            }
        };
        QTemporaryDir Directory; QMenuBar Bar; QAction Copy("복사", &Bar); QMenu Scripts("자동화", &Bar);
        int Executions = 0; connect(&Copy, &QAction::triggered, &Bar, [&] { ++Executions; });
        UserMenu Menu(&Bar, QDir(Directory.path()).filePath("menu-bar.json"), MenuBytes(), {{"hc.file.copy", &Copy}}, {{"automation", &Scripts}});
        QVERIFY(Menu.Reload());
        List Files;
        Files.keys_ = EffectiveShortcuts(QJsonObject{{"shortcutPreset", "prototype"}}, QJsonObject{{"F5", QJsonValue::Null}, {"Ctrl+Alt+C", "hc.file.copy"}});
        Files.invoke_ = [&](const QString& Id) { if (Id != "hc.file.copy") return false; Copy.trigger(); return true; };
        QTest::keyClick(&Files, Qt::Key_F5); QCOMPARE(Executions, 0);
        QTest::keyClick(&Files, Qt::Key_C, Qt::ControlModifier | Qt::AltModifier); QCOMPARE(Executions, 1);
        Bar.actions()[0]->menu()->actions()[0]->trigger(); QCOMPARE(Executions, 2);
        fm::ui::FunctionKeyBar Buttons; auto* Button = Buttons.addKey({}, "복사"); BindFunctionButton(Button, &Copy);
        Button->click(); QCOMPARE(Executions, 3);
        QLineEdit Input; QTest::keyClicks(&Input, "copy"); QCOMPARE(Input.text(), "copy"); QCOMPARE(Executions, 3);
    }
    void videoShortcutsStayLocal()
    {
        constexpr auto Scope = InputScope::VideoView;
        QCOMPARE(ScopeFromKey("videoView"), Scope);
        const auto Defaults = DefaultScopeShortcuts(Scope);
        QCOMPARE(Defaults.size(), 30);
        QCOMPARE(CommandId(Defaults.value(Qt::Key_F11)), QString("hc.video.fullscreen"));
        QVERIFY(IsProtectedScopeKey(Qt::Key_F11, InputScope::TagView));
        for (const auto Key : {Qt::CTRL | Qt::ALT | Qt::Key_F8, Qt::CTRL | Qt::ALT | Qt::Key_F9}) {
            QVERIFY(!Defaults.contains(Key));
            QVERIFY(IsProtectedScopeKey(Key, Scope));
        }
        for (const auto& Item : hc::video::ShortcutDefaults) {
            QCOMPARE(HomeScope(Item.id_), Scope);
            QVERIFY(!ScopeAccepts(InputScope::Global, Item.id_));
            QVERIFY(ScopeAccepts(Scope, Item.id_));
            QVERIFY(!IsProtectedScopeKey(Item.key_, Scope));
            QCOMPARE(CommandId(Defaults.value(Item.key_)), QString::fromLatin1(Item.id_));
            QVERIFY(!FindCommand(Item.id_).Desc.isEmpty());
            const auto Text = QKeySequence(Item.key_).toString(QKeySequence::PortableText);
            QCOMPARE(QKeySequence::fromString(Text, QKeySequence::PortableText)[0], Item.key_);
        }
        const QJsonObject Overrides{{"videoView", QJsonObject{{"Space", QJsonValue::Null}, {"Ctrl+K", "hc.video.playPause"},
            {"Tab", "hc.video.pip"}, {"Ctrl+Q", "hc.video.pip"}, {"Ctrl+C", "hc.file.copy"}}},
            {"Ctrl+K", "hc.video.playPause"}, {"tagView", QJsonObject{{"Ctrl+K", "hc.video.playPause"}}}};
        QVERIFY(IsProtectedScopeKey(Qt::CTRL | Qt::ALT | Qt::Key_Up, Scope));
        QVERIFY(IsProtectedScopeKey(Qt::SHIFT | Qt::Key_Tab, Scope));
        const auto Mapped = VideoPlayerKeys(QJsonObject{{"videoView", QJsonObject{
            {"Ctrl+K", "hc.video.playPause"}, {"P", QJsonValue::Null}}}});
        QCOMPARE(Mapped.size(), Defaults.size());
        QCOMPARE(Mapped["hc.video.playPause"], QKeySequence(Qt::CTRL | Qt::Key_K));
        QVERIFY(Mapped["hc.video.pip"].isEmpty());
        const auto Values = EffectiveScopeShortcuts(Overrides, Scope);
        QVERIFY(!Values.contains(Qt::Key_Space));
        QVERIFY(!Values.contains(Qt::Key_Tab));
        QVERIFY(!Values.contains(Qt::CTRL | Qt::Key_Q));
        QCOMPARE(CommandId(Values.value(Qt::CTRL | Qt::Key_K)), QString("hc.video.playPause"));
        QCOMPARE(CommandId(Values.value(Qt::CTRL | Qt::Key_C)), QString("hc.video.copy"));
        QVERIFY(!EffectiveScopeShortcuts(Overrides, InputScope::TagView).contains(Qt::CTRL | Qt::Key_K));
        const auto Global = EffectiveShortcuts({}, Overrides);
        QCOMPARE(Global, DefaultShortcuts({}));
        QCOMPARE(CommandId(Global.value(Qt::CTRL | Qt::ALT | Qt::Key_Up)), QString("hc.audio.playPause"));
        QKeyEvent Earlier(QEvent::KeyPress, Qt::Key_Less, Qt::ShiftModifier);
        QCOMPARE(ScopeShortcut(Earlier, Overrides, Scope), QString("hc.video.subtitleEarlier"));
    }
    void processServiceScopes()
    {
        // 보기 범위 명령은 전역 키 맵에 들어가지 않는다. hc.process.run만 전역에서도 쓸 수 있다.
        const auto Global = DefaultShortcuts(QJsonObject{{"useBuiltInShortcuts", true}});
        for (auto It = Global.begin(); It != Global.end(); ++It) QVERIFY2(!IsViewScopedCommand(CommandId(It.value())), qPrintable(It.value()));
        QVERIFY(IsViewScopedCommand("hc.process.terminate")); QVERIFY(IsViewScopedCommand("hc.service.stop"));
        QVERIFY(IsViewScopedCommand("hc.system.refreshPause")); QVERIFY(!IsViewScopedCommand("hc.process.run"));
        QCOMPARE(HomeScope("hc.service.stop"), InputScope::ServiceView); QCOMPARE(HomeScope("hc.process.copy"), InputScope::ProcessView);
        QCOMPARE(HomeScope("hc.process.run"), InputScope::Global); QCOMPARE(HomeScope("hc.file.copy"), InputScope::Global);
        QVERIFY(ScopeAccepts(InputScope::ProcessView, "hc.process.run")); QVERIFY(!ScopeAccepts(InputScope::ServiceView, "hc.process.terminate"));
        QVERIFY(ScopeAccepts(InputScope::ServiceView, "hc.system.refreshPause")); QVERIFY(!ScopeAccepts(InputScope::Global, "hc.service.start"));

        // 같은 F8이 범위마다 다른 명령을 부른다. 사용자 지정은 범위 안에서만 적용되고 null은 해제다.
        QKeyEvent F8(QEvent::KeyPress, Qt::Key_F8, Qt::NoModifier), ShiftF8(QEvent::KeyPress, Qt::Key_F8, Qt::ShiftModifier), CtrlK(QEvent::KeyPress, Qt::Key_K, Qt::ControlModifier);
        QCOMPARE(ScopeShortcut(F8, {}, InputScope::ProcessView), QString("hc.process.terminate"));
        QCOMPARE(ScopeShortcut(ShiftF8, {}, InputScope::ProcessView), QString("hc.process.terminateTree"));
        QCOMPARE(ScopeShortcut(F8, {}, InputScope::ServiceView), QString("hc.service.stop"));
        const QJsonObject Overrides{{"processView", QJsonObject{{"F8", QJsonValue::Null}, {"Ctrl+K", "hc.process.terminate"}}}};
        QVERIFY(ScopeShortcut(F8, Overrides, InputScope::ProcessView).isEmpty());
        QCOMPARE(ScopeShortcut(CtrlK, Overrides, InputScope::ProcessView), QString("hc.process.terminate"));
        QCOMPARE(ScopeShortcut(F8, Overrides, InputScope::ServiceView), QString("hc.service.stop"));
        // 다른 범위의 명령은 사용자 지정으로도 들어오지 않는다.
        QVERIFY(ScopeShortcut(CtrlK, QJsonObject{{"serviceView", QJsonObject{{"Ctrl+K", "hc.process.terminate"}}}}, InputScope::ServiceView).isEmpty());

        // 패널 전환·탭·찾기 키는 보기 범위에서 다시 정의할 수 없다.
        QVERIFY(IsProtectedScopeKey(QKeyCombination(Qt::Key_Tab))); QVERIFY(IsProtectedScopeKey(QKeyCombination(Qt::AltModifier, Qt::Key_F1)));
        QVERIFY(!IsProtectedScopeKey(QKeyCombination(Qt::Key_F8)));

        // 시스템 보기에서 살아 있는 전역 명령과 막히는 파일 명령
        for (const auto* Id : {"hc.tab.new", "hc.navigate.refresh", "hc.search.focus", "hc.panel.switch", "hc.navigate.back", "hc.process.run", "hc.panel.locationMenuLeft"})
            QVERIFY2(IsSystemViewGlobalCommand(Id), Id);
        for (const auto* Id : {"hc.file.copy", "hc.file.delete", "hc.selection.all", "hc.clipboard.paste", "hc.navigate.parent"})
            QVERIFY2(!IsSystemViewGlobalCommand(Id), Id);

        // 보기별 기능 키 막대
        const auto Processes = FunctionCommandsFor({}, FunctionBarKind::ProcessView), Services = FunctionCommandsFor({}, FunctionBarKind::ServiceView);
        QCOMPARE(Processes.size(), 9); QCOMPARE(Services.size(), 9);
        QVERIFY(Processes.contains("hc.process.terminate")); QVERIFY(Services.contains("hc.service.stop"));
        QCOMPARE(FunctionCommandsFor({}, FunctionBarKind::File), FunctionCommands({}));
        auto Custom = Processes; Custom[0] = "hc.process.copy";
        const QJsonObject General{{"functionBars", QJsonObject{{"processView", QJsonObject{{"commands", QJsonArray::fromStringList(Custom)}, {"captions", QJsonArray{"복사하기"}}}}}}};
        QCOMPARE(FunctionCommandsFor(General, FunctionBarKind::ProcessView).value(0), QString("hc.process.copy"));
        QCOMPARE(FunctionCaptionFor(General, FunctionBarKind::ProcessView, 0, "hc.process.copy", "x"), QString("복사하기"));
        QCOMPARE(FunctionCommandsFor(General, FunctionBarKind::ServiceView), Services);
    }
    void systemMenuResource()
    {
        QStringList Commands;
        for (const auto& Menu : QJsonDocument::fromJson(hc::defaults::MenuBarDefaults()).object()["menus"].toArray())
            if (Menu.toObject()["id"] == "tools")
                for (const auto& Item : Menu.toObject()["items"].toArray())
                    if (Item.toObject()["id"] == "system")
                        for (const auto& Child : Item.toObject()["items"].toArray()) if (Child.toObject().contains("command")) Commands.append(Child.toObject()["command"].toString());
        QVERIFY(Commands.contains("hc.system.processes.open")); QVERIFY(Commands.contains("hc.system.services.open"));
        for (const auto& Id : Commands) QVERIFY2(!FindCommand(Id).Name.isEmpty(), qPrintable(Id));
    }
    void defaultResource()
    {
        const auto Definition = MenuDefinition::Parse(hc::defaults::MenuBarDefaults(), {}, {"plugins", "automation", "tabColor", "tabLock", "tabRecent", "tabGroups"});
        QVERIFY2(Definition.error_.isEmpty(), qPrintable(Definition.error_)); QCOMPARE(Definition.menus_.size(), 10);
        QVERIFY(hc::defaults::MenuBarDefaults().contains("hc.tag.organize"));
    }
    void hyperSearchGlobalShortcut()
    {
        const auto Key = QKeySequence("Alt+F7")[0];
        QJsonObject General{{"useBuiltInShortcuts", true}};
        QJsonObject Overrides{{"Alt+F7", QJsonValue::Null}};
        QVERIFY(!EffectiveShortcuts(General, Overrides).contains(Key));
        General["globalShortcuts"] = QJsonObject{{"hc.search.window", true}};
        QCOMPARE(CommandId(EffectiveShortcuts(General, Overrides).value(Key)), "hc.search.window");
        Overrides["Ctrl+F7"] = "hc.search.window";
        QVERIFY(!EffectiveShortcuts(General, Overrides).contains(Key));
        Overrides.remove("Ctrl+F7");
        Overrides["Alt+F7"] = "hc.file.copy";
        QCOMPARE(CommandId(EffectiveShortcuts(General, Overrides).value(Key)), "hc.file.copy");
        General["useBuiltInShortcuts"] = false;
        QVERIFY(!EffectiveShortcuts(General, {}).contains(Key));
    }
    void hyperSearchWindow()
    {
        const auto Command = FindCommand("hc.search.window");
        QCOMPARE(Command.Desc, QStringLiteral("파일 검색 창 열기 (HyperSearch)"));
        QVERIFY(IsSystemViewGlobalCommand("hc.search.window"));
        QCOMPARE(MenuIconKey("hc.search.window"), "searchwindow");
        const auto Keys = DefaultShortcuts(QJsonObject{{"useBuiltInShortcuts", true}});
        QCOMPARE(CommandId(Keys.value(QKeySequence("Alt+F7")[0])), "hc.search.window");
        QCOMPARE(CommandId(Keys.value(QKeySequence("Ctrl+Alt+F")[0])), "hc.search.everything");
        QCOMPARE(CommandId(Keys.value(QKeySequence("Ctrl+Alt+F12")[0])), "hc.viewer.returnFocus");
        const auto Definition = MenuDefinition::Parse(hc::defaults::MenuBarDefaults(), {}, {"plugins", "automation", "tabColor", "tabLock", "tabRecent", "tabGroups"});
        for (const auto& Menu : Definition.menus_) {
            if (Menu.id_ != "navigate") continue;
            QStringList Items;
            for (const auto& Node : Menu.items_) Items.append(Node.command_);
            const auto At = Items.indexOf("hc.search.window");
            QVERIFY(At > 0);
            QCOMPARE(Items.value(At - 1), "hc.search.everything");
            QCOMPARE(Items.value(At + 1), "hc.search.openLocation");
            return;
        }
        QFAIL("navigate");
    }
    void renamedStockLabelFollowsCurrentDefault()
    {
        QCOMPARE(FindCommand("hc.search.everything").Desc, QStringLiteral("파일 색인 서비스에서 찾기"));
        const auto Defaults = QJsonDocument::fromJson(hc::defaults::MenuBarDefaults()).object()["menus"].toArray();
        const auto Label = [&](const QString& Saved) {
            // A menu-bar.json written by an earlier version keeps that version's stock label.
            auto Bytes = hc::defaults::MenuBarDefaults();
            Bytes.replace(QStringLiteral("파일 색인 서비스에서 찾기").toUtf8(), Saved.toUtf8());
            auto Definition = MenuDefinition::Parse(Bytes, {}, {"plugins", "automation", "tabColor", "tabLock", "tabRecent", "tabGroups"});
            if (!Definition.error_.isEmpty()) return QStringLiteral("error: ") + Definition.error_;
            Definition.TranslateDefaultLabels(Defaults);
            const auto Find = [&](auto&& Self, const QList<hc::ui::MenuNode>& Nodes) -> QString {
                for (const auto& Node : Nodes) {
                    if (Node.id_ == "find-everything") return Node.label_;
                    if (const auto Child = Self(Self, Node.items_); !Child.isNull()) return Child;
                }
                return {};
            };
            return Find(Find, Definition.menus_);
        };
        QCOMPARE(Label(QStringLiteral("Everything에서 찾기")), QStringLiteral("파일 색인 서비스에서 찾기"));
        QCOMPARE(Label(QStringLiteral("파일 색인 서비스에서 찾기")), QStringLiteral("파일 색인 서비스에서 찾기"));
        QCOMPARE(Label(QStringLiteral("내 색인 검색")), QStringLiteral("내 색인 검색"));
    }
    void stockSelectionMenuUpgradePreservesUserFile()
    {
        QTemporaryDir Directory; QMenuBar Bar; QAction Select("Select", &Bar), Toggle("Toggle", &Bar);
        QMenu Plugins("Plugins", &Bar), Scripts("Automation", &Bar), Colors("Colors", &Bar), Locks("Locks", &Bar), Recent("Recent", &Bar), Groups("Groups", &Bar);
        auto Root = QJsonDocument::fromJson(hc::defaults::MenuBarDefaults()).object(); auto Menus = Root["menus"].toArray();
        for (qsizetype I = 0; I < Menus.size(); ++I) if (Menus[I].toObject()["id"] == "select") {
            auto Old = Menus[I].toObject();
            Old["items"] = QJsonArray{QJsonObject{{"id", "invert"}, {"command", "hc.selection.invert"}, {"label", QStringLiteral("선택 반전 · 다음 항목")}}};
            Menus[I] = Old;
        }
        Root["menus"] = Menus; const auto Bytes = QJsonDocument(Root).toJson();
        const auto Path = Directory.filePath("menu-bar.json"); QFile File(Path); QVERIFY(File.open(QIODevice::WriteOnly));
        QCOMPARE(File.write(Bytes), Bytes.size()); File.close();
        UserMenu Menu(&Bar, Path, hc::defaults::MenuBarDefaults(), {{"hc.selection.select", &Select}, {"hc.selection.invert", &Toggle}}, {{"plugins", &Plugins}, {"automation", &Scripts}, {"tabColor", &Colors}, {"tabLock", &Locks}, {"tabRecent", &Recent}, {"tabGroups", &Groups}});
        QVERIFY(Menu.Reload()); QVERIFY(Bar.findChild<QAction*>("hc.userMenu.select-items"));
        QVERIFY(File.open(QIODevice::ReadOnly)); QCOMPARE(File.readAll(), Bytes);
    }
    void userMenuIconsAreMenuOnly()
    {
        // 시안 12차: 주 메뉴는 fm::ui::Menu, 명령마다 만든 메뉴 액션에 메뉴 전용 그림 키(fm.menuIcon)를 붙이고 명령 액션의 아이콘은 옮기지 않는다.
        // 하위 메뉴는 기본 노드 id, 구역은 머리 항목, 표에 없는 명령은 키를 붙이지 않는다.
        QTemporaryDir Directory; QMenuBar Bar; QAction Select("Select", &Bar), Copy("Copy", &Bar), Create("Create", &Bar);
        Copy.setIcon(fm::style::menuIcon(u"copy"));
        QMenu Plugins("Plugins", &Bar), Scripts("Automation", &Bar), Colors("Colors", &Bar), Locks("Locks", &Bar), Recent("Recent", &Bar), Groups("Groups", &Bar);
        UserMenu Menu(&Bar, Directory.filePath("menu-bar.json"), hc::defaults::MenuBarDefaults(),
            {{"hc.selection.select", &Select}, {"hc.file.copy", &Copy}, {"hc.archive.create", &Create}}, {{"plugins", &Plugins}, {"automation", &Scripts}, {"tabColor", &Colors}, {"tabLock", &Locks}, {"tabRecent", &Recent}, {"tabGroups", &Groups}});
        QVERIFY(Menu.Reload());
        for (auto* Root : Bar.actions()) QVERIFY2(qobject_cast<fm::ui::Menu*>(Root->menu()), qPrintable(Root->text()));
        auto* SelectItem = Bar.findChild<QAction*>("hc.userMenu.select-items"); QVERIFY(SelectItem);
        QCOMPARE(SelectItem->property(fm::style::kMenuIconProperty).toString(), QStringLiteral("selplus"));
        auto* CopyItem = Bar.findChild<QAction*>("hc.userMenu.copy"); QVERIFY(CopyItem);
        QCOMPARE(CopyItem->property(fm::style::kMenuIconProperty).toString(), QStringLiteral("copy"));
        QVERIFY(CopyItem->icon().isNull());  // 도구 막대의 색 그림은 메뉴 액션으로 옮기지 않는다
        auto* Archives = Bar.findChild<QMenu*>("hc.userMenu.archives"); QVERIFY(qobject_cast<fm::ui::Menu*>(Archives));
        QCOMPARE(Archives->menuAction()->property(fm::style::kMenuIconProperty).toString(), QStringLiteral("archive"));
        QCOMPARE(Bar.findChild<QAction*>("hc.userMenu.zip")->property(fm::style::kMenuIconProperty).toString(), QStringLiteral("compress"));
        QCOMPARE(Plugins.menuAction()->property(fm::style::kMenuIconProperty).toString(), QStringLiteral("puzzle"));
        QCOMPARE(Scripts.menuAction()->property(fm::style::kMenuIconProperty).toString(), QStringLiteral("bolt"));
        // 메뉴 파일에 이름을 적은 구역은 그 이름으로, 적지 않은 구역은 만든 쪽의 이름으로 보인다.
        QCOMPARE(Colors.title(), QStringLiteral("색(&O)")); QCOMPARE(Plugins.title(), QStringLiteral("Plugins"));
        QCOMPARE(Locks.menuAction()->property(fm::style::kMenuIconProperty).toString(), QStringLiteral("lock"));
        // 이 실행에 없는 명령(사용할 수 없어 꺼진 항목)도 그림은 같다 — 꺼짐 색으로 그려진다
        QCOMPARE(Bar.findChild<QAction*>("hc.userMenu.edit")->property(fm::style::kMenuIconProperty).toString(), QStringLiteral("edit"));
        // 표의 키는 모두 그림이 있다
        for (const auto* Id : {"hc.viewer.open", "hc.file.delete", "hc.selection.invert", "hc.navigate.enterFile", "hc.tag.extractArt",
                               "hc.system.startAdminHelper", "hc.menu.reload", "hc.app.about", "hc.clipboard.paste"})
            QVERIFY2(fm::style::hasMenuIcon(hc::ui::MenuIconKey(QString::fromLatin1(Id))), Id);
        QVERIFY(hc::ui::MenuIconKey("hc.no.such.command").isEmpty());
    }
};
QTEST_MAIN(CommandUiTests)
#include "tstCommandUi.moc"
