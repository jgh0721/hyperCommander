#include "stdafx.h"
#include "UniqueLibs/settings/appSettings.hpp"
#include "HyperCommander/UIs/bookFolders.hpp"
#include "UniqueLibs/audio/audioMenuMigration.hpp"
#include "UniqueLibs/ProductContants.hpp"
#include "UniqueLibs/ProductDefaults_Compare.hpp"
#include "UniqueLibs/quickFindSettings.hpp"
#include "UniqueLibs/video/videoFormats.hpp"
#include "UniqueLibs/directoryRefreshSettings.hpp"
#include "UniqueLibs/soloSettings.hpp"
#include "UniqueLibs/tabs/tabSettings.hpp"
#include <QtTest>
#include <QDirIterator>
#include <QTemporaryDir>
using namespace hc::settings;
class SettingsTests : public QObject {
    Q_OBJECT
private:
    static QByteArray Bytes(const QString& Path) { QFile File(Path); if (!File.open(QIODevice::ReadOnly)) return {}; return File.readAll(); }
    static bool Write(const QString& Path, const QByteArray& Data) { QFile File(Path); return File.open(QIODevice::WriteOnly) && File.write(Data) == Data.size(); }
private slots:
    void bookSettingsDraft()
    {
        QTemporaryDir Dir;
        QVERIFY(Dir.isValid());
        Repository Repo(Dir.path());
        Repo.BeginEdit();
        auto Value = Repo.Read(Section::Books).toObject();
        QCOMPARE(Value["folders"].toArray().size(), 0);
        QVERIFY(QDir(Dir.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty());
        Value["newDays"] = 30;
        QVERIFY(Repo.Put(Section::Books, Value));
        Repo.DiscardEdit();
        QCOMPARE(Repo.Read(Section::Books).toObject()["newDays"].toInt(), 14);
        QVERIFY(!QFileInfo::exists(Repo.FileName()));
        Repo.BeginEdit();
        QVERIFY(Repo.Put(Section::Books, Value));
        QVERIFY(Repo.Commit());
        QCOMPARE(Repository(Dir.path()).Read(Section::Books).toObject()["newDays"].toInt(), 30);

        // 2번째 프로세스가 폴더를 먼저 저장하면 기존 Commit의 충돌 검사가 파일을 지킨다.
        Repository Other(Dir.path());
        const QJsonArray Folders{QJsonObject{{"path", Dir.filePath("shelf")}}};
        Value["folders"] = Folders;
        QVERIFY(Other.Put(Section::Books, Value));
        auto Draft = Repo.Read(Section::Books).toObject();
        Draft["initialView"] = "list";
        QVERIFY(Repo.Put(Section::Books, Draft));
        QVERIFY(!Repo.Commit());
        QVERIFY(!Repo.Error().isEmpty());
        QVERIFY(Repo.Editing());
        QCOMPARE(Repo.Read(Section::Books).toObject()["initialView"].toString(), "list");
        QCOMPARE(Repository(Dir.path()).Read(Section::Books).toObject()["folders"].toArray(), Folders);
        Repo.DiscardEdit();
        QCOMPARE(Repo.Read(Section::Books).toObject()["folders"].toArray(), Folders);
        QVERIFY(!QFileInfo::exists(Dir.filePath("meta/library.db")));
    }

    void bookSettingsMerge()
    {
        using namespace hc::books;
        Settings Base;
        QVERIFY(AppendFolders(Base, {"C:/one", "C:/two"}));
        auto Latest = Base, Edited = Base;
        Latest.resume_ = false;
        Latest.folders_[0].automatic_ = false;
        QVERIFY(AppendFolders(Latest, {"C:/added"}));
        QVERIFY(!AppendFolders(Latest, {"c:\\ADDED\\"}));
        Edited.folders_[0].kinds_.append(Kind::Pdf);
        Edited.folders_.removeLast();
        Edited.initialView_ = View::Spine;
        QVERIFY(AppendFolders(Edited, {"C:/new"}));
        const auto Merged = MergeSettings(Base, Edited, Latest);
        QCOMPARE(Merged.folders_.size(), 3);
        QCOMPARE(Merged.folders_[1].path_, "C:/added");
        QCOMPARE(Merged.folders_[2].path_, "C:/new");
        QVERIFY(!Merged.folders_[0].automatic_);
        QVERIFY(Merged.folders_[0].kinds_.contains(Kind::Pdf));
        QVERIFY(!Merged.resume_);
        QCOMPARE(Merged.initialView_, View::Spine);
    }

    void productDefaultLocationsAndTypedReaders()
    {
        QTemporaryDir Temp;
        QCOMPARE(QFileInfo(ProfileConfig::FileName(Temp.path())).fileName(), QString("HyperCommander.json"));
        QCOMPARE(QFileInfo(UnifiedConfig::FileName(Temp.path())).fileName(), QString("HyperEditor.json"));
        QCOMPARE(QFileInfo(hc::defaults::compare::SettingsFile(Temp.path())).fileName(), QString("HyperCompare.json"));
        QCOMPARE(hc::refresh::Settings::FromJson({}).ToJson(), hc::defaults::DirectoryRefresh());
        QCOMPARE(hc::quickfind::Settings::FromJson({}).ToJson(), hc::defaults::QuickFind());
        auto Refresh = hc::defaults::DirectoryRefresh(); Refresh["names"] = false; Refresh["fallbackSeconds"] = 37;
        QCOMPARE(hc::refresh::Settings::FromJson(Refresh).ToJson(), Refresh);
        auto Quick = hc::defaults::QuickFind(); Quick["enabled"] = false; Quick["activation"] = "typing"; Quick["scope"] = "everything";
        QCOMPARE(hc::quickfind::Settings::FromJson(Quick).ToJson(), Quick);
        QVERIFY(!QFileInfo::exists(ProfileConfig::FileName(Temp.path())));
        QCOMPARE(hc::defaults::DefaultValue("pluginRecord/hostEnabled"), QJsonValue(false));
        QCOMPARE(hc::defaults::DefaultValue("columnAutoSelection/enabled"), QJsonValue(false));
    }
    void productDefaultDefinitionsStayInPolicyHeaders()
    {
        // PowerShell Direct 시험에서는 동일한 소스 스냅샷을 게스트 임시 폴더로 전달한다.
        const QDir Root(qEnvironmentVariable("HC_TEST_SOURCE_DIR", qEnvironmentVariable("HC_SETTINGS_SOURCE_DIR", QString::fromUtf8(HC_PRODUCT_SOURCE_DIR))));
        const QSet<QString> Policies{"UniqueLibs/productDefaults.hpp", "UniqueLibs/ProductDefaults_Edit.hpp", "UniqueLibs/ProductDefaults_Compare.hpp"};
        const QRegularExpression FileName("\"(?:HyperCommander\\.json|HyperEditor\\.json|HyperCompare\\.json|menu-bar\\.json|epub-reading\\.json|epub-profiles\\.json|HyperViewer-reading\\.json|HyperEditor\\.epub-workspace\\.json|lsplugin\\.ini|fsplugin\\.ini|contentplugin\\.ini)\"");
        const QRegularExpression Shortcut("(?:setShortcuts?\\s*\\(\\s*|new\\s+QShortcut\\s*\\(\\s*)QKeySequence\\s*(?:\\(\\s*(?:Qt::|\"|QString\\s*\\()|::(?!fromString\\b))|addAction\\(\\s*(?:tr|QObject::tr)\\([^\\n]*?\\),\\s*QKeySequence::(?!fromString\\b)");
        const QRegularExpression NativeShortcut("SCI_(?:ASSIGN|CLEAR)CMDKEY\\s*\\),\\s*(?:SCK_|[0-9]|\')");
        const QRegularExpression KeyAlias("\\{\\s*\"edit[.][^\"]+\",\\s*\"(?:Ctrl|Alt|Shift)[+]");
        const QRegularExpression LiteralDefault("(?:\\[[^\\]\\n]+\\]|\\.value\\([^\\)\\n]+\\))\\s*\\.to(?:Bool|Int|Double|String)\\(\\s*(?:true\\b|false\\b|\\d+|\")");
        const QSet<QString> SettingsReaders{
            "UniqueLibs/directoryRefreshSettings.hpp", "UniqueLibs/quickFindSettings.hpp", "UniqueLibs/settings/updateSettings.hpp",
            "HyperCommander/UIs/Components/thumbnailSettings.hpp", "HyperCommander/UIs/Components/filePanelSettings.hpp",
            "UniqueLibs/itemSelection.hpp", "UniqueLibs/columnAutoSelection.hpp", "UniqueLibs/builtinPluginCatalog.hpp",
            "UniqueLibs/qtPluginHostSettings.cpp", "UniqueLibs/qtPluginManagementPage.cpp", "pluginHost/pluginApplicationRule.hpp",
            "UniqueLibs/document/documentSettingsDialog.cpp", "UniqueLibs/document/documentThemeAdapter.cpp",
            "HyperCompare/widgets/compareSettings.cpp", "HyperEditor/src/core/ExternalChangeWatcher.cpp"};
        QVERIFY(FileName.isValid()); QVERIFY(Shortcut.isValid()); QVERIFY(NativeShortcut.isValid()); QVERIFY(KeyAlias.isValid()); QVERIFY(LiteralDefault.isValid());
        QStringList Problems; int Scanned = 0;
        for (const auto& Folder : {"HyperCommander", "HyperEditor", "HyperCompare", "UniqueLibs", "pluginHost", "tools/epub/render", "commonLibs/columns"}) {
            QDirIterator Files(Root.filePath(Folder), {"*.cpp", "*.hpp", "*.h"}, QDir::Files, QDirIterator::Subdirectories);
            while (Files.hasNext()) {
                const auto Path = Files.next(), Relative = Root.relativeFilePath(Path);
                if (Relative.contains("/tests/") || Relative.contains("/thirdparty/") || QFileInfo(Path).fileName().startsWith("test") || Policies.contains(Relative)) continue;
                QFile File(Path); QVERIFY2(File.open(QIODevice::ReadOnly), qPrintable(Relative));
                auto Text = QString::fromUtf8(File.readAll()); ++Scanned;
                Text.remove(QRegularExpression("/\\*[\\s\\S]*?\\*/|^\\s*//[^\\n]*", QRegularExpression::MultilineOption));
                if (FileName.match(Text).hasMatch()) Problems.append(Relative + ": settings file location outside policy");
                if (Shortcut.match(Text).hasMatch() || NativeShortcut.match(Text).hasMatch() || KeyAlias.match(Text).hasMatch()) Problems.append(Relative + ": shortcut default outside policy");
                if (SettingsReaders.contains(Relative) && LiteralDefault.match(Text).hasMatch()) Problems.append(Relative + ": literal settings fallback outside policy");
            }
        }
        QVERIFY2(Problems.isEmpty(), qPrintable(Problems.join('\n')));
        QVERIFY(Scanned > 100);
    }
    void freshInstallationPreferences()
    {
        QTemporaryDir Temp; Repository Fresh(Temp.path());
        const auto General = Fresh.Read(Section::General).toObject();
        QCOMPARE(General["shortcutPreset"].toString(), QString("product"));
        QCOMPARE(General["themeMode"].toString(), QString("dark"));
        QCOMPARE(General["iconMode"].toString(), QString("all"));
        QCOMPARE(General["directoryStyle"].toString(), QString("brackets"));
        const auto Appearance = Fresh.Read(Section::Appearance).toObject();
        QCOMPARE(Appearance["inverseCursor"], QJsonValue(false));
        QCOMPARE(Appearance["inverseSelection"], QJsonValue(true));
        const auto Options = Fresh.Read(Section::Options).toObject();
        QCOMPARE(Options["deleteToRecycle"], QJsonValue(false));
        QCOMPARE(Options["deleteWhileListing"], QJsonValue(true));
        QCOMPARE(Options["renameInDialog"], QJsonValue(false));
        QCOMPARE(Options["copyStreams"], QJsonValue(true));
        bool Hidden = false;
        for (const auto& Value : Options["fileColorRules"].toObject()["groups"].toArray()) {
            const auto Group = Value.toObject();
            if (Group["id"] != "default.hidden") continue;
            Hidden = true; QCOMPARE(Group["font"].toObject()["dim"], QJsonValue(true));
        }
        QVERIFY(Hidden); QVERIFY(!QFileInfo::exists(Fresh.FileName()));
        QVERIFY(Fresh.Commit()); Repository Reload(Temp.path()); QCOMPARE(Reload.Object(), Fresh.Object());
    }
    void existingInstallationPreferencesStayStable()
    {
        QTemporaryDir Temp;
        auto Original = hc::defaults::Settings(true);
        auto General = Original["general"].toObject(); General["shortcutPreset"] = "prototype"; Original["general"] = General;
        Original["shortcuts"] = QJsonObject{{"Ctrl+M", "hc.file.batchRename"}, {"F2", QJsonValue::Null}};
        const auto Before = QJsonDocument(Original).toJson();
        const auto Path = QDir(Temp.path()).filePath("settings.json"); QVERIFY(Write(Path, Before));
        Repository Existing(Temp.path());
        QCOMPARE(Existing.Read(Section::General).toObject(), General);
        QCOMPARE(Existing.Read(Section::Appearance).toObject(), Original["appearance"].toObject());
        QCOMPARE(Existing.Read(Section::Shortcuts).toObject(), Original["shortcuts"].toObject());
        const auto Options = Existing.Read(Section::Options).toObject();
        QCOMPARE(Options["deleteToRecycle"], QJsonValue(true));
        QCOMPARE(Options["renameInDialog"], QJsonValue(true));
        QCOMPARE(Options["copyStreams"], QJsonValue(false));
        QVERIFY(Options["fileColorRules"].toObject()["groups"].toArray().isEmpty());
        QCOMPARE(Bytes(Path), Before);
    }
    void videoDefaultsAndRepair()
    {
        QTemporaryDir Temp;
        const auto Path = ProfileConfig::FileName(Temp.path());
        const auto Defaults = hc::defaults::VideoPlayer();
        const auto Read = [](Repository& Settings) {
            return Settings.Read(Section::General).toObject()["videoPlayer"].toObject();
        };
        QJsonObject Original{{"schemaVersion", hc::defaults::Settings(true).value("schemaVersion")}, {"general", QJsonObject{}}};
        QVERIFY(Write(Path, QJsonDocument(Original).toJson()));
        Repository Legacy(Temp.path());
        QCOMPARE(Read(Legacy), Defaults);
        QCOMPARE(Defaults["quickAction"].toString(), QString("still"));
        QCOMPARE(Defaults["posterPercent"].toInt(), 10);
        QCOMPARE(Defaults["pipOnExit"].toString(), QString("close"));
        QCOMPARE(Defaults["audioDevice"], QJsonValue(QStringLiteral("")));
        const QJsonObject Partial{{"volume", 201}, {"muted", true}, {"resume", 1}, {"posterPercent", 1.5},
            {"stepSeconds", 0}, {"quickAction", "play"}, {"atEnd", "unsupported"}, {"pipCorner", "center"},
            {"materializeLimitMiB", 8193}, {"audioDevice", QString(1025, QChar('x'))}, {"extensions", "mkv"}, {"custom", "keep"},
            {"subtitle", QJsonObject{{"size", 201}, {"bottom", -1}, {"outline", 5}, {"color", "invalid"}, {"bold", false}}}};
        Original["general"] = QJsonObject{{"videoPlayer", Partial}};
        QVERIFY(Write(Path, QJsonDocument(Original).toJson()));
        Repository Settings(Temp.path());
        auto Expected = Defaults;
        Expected["quickAction"] = "play"; Expected["muted"] = true; Expected["extensions"] = "mkv"; Expected["custom"] = "keep";
        auto Subtitle = Defaults["subtitle"].toObject(); Subtitle["bold"] = false; Expected["subtitle"] = Subtitle;
        QCOMPARE(Read(Settings), Expected);
        QVERIFY(Settings.Issues().contains("general.videoPlayer.subtitle.size"));
        auto General = Settings.Read(Section::General).toObject();
        Expected["audioDevice"] = QString(1024, QChar('x'));
        Expected["volume"] = 200; Expected["pipOnExit"] = "keep"; Expected["extensions"] = "";
        General["videoPlayer"] = Expected;
        QVERIFY2(Settings.Put(Section::General, General), qPrintable(Settings.Error()));
        Repository Reload(Temp.path());
        QCOMPARE(Read(Reload), Expected);
    }
    void videoExtensionAndContent()
    {
        using hc::video::IsVideoDocument;
        const auto Extensions = hc::video::VideoExtensions({});
        QCOMPARE(Extensions.size(), 20);
        QVERIFY(IsVideoDocument("MKV", {}, Extensions));
        QVERIFY(!IsVideoDocument("ts", "const sample = 1", Extensions));
        QVERIFY(!IsVideoDocument("ts", "<?xml version='1.0'?><TS>", Extensions));
        QVERIFY(!IsVideoDocument("vob", "not a movie", Extensions));
        QVERIFY(IsVideoDocument("VOB", QByteArray::fromHex("000001ba44"), Extensions));
        for (const int Stride : {188, 192}) {
            QByteArray Prefix(512, char(0));
            const int Offset = Stride - 188;
            Prefix[Offset] = Prefix[Offset + Stride] = Prefix[Offset + 2 * Stride] = 0x47;
            QVERIFY(IsVideoDocument("ts", Prefix, Extensions));
            QVERIFY(!IsVideoDocument("ts", Prefix.left(Offset + 2 * Stride), Extensions));
        }
        const auto Custom = hc::video::VideoExtensions(QJsonObject{{"extensions", "*.Mkv .mkv;foo,*"}});
        QCOMPARE(Custom, (QStringList{"mkv", "foo"}));
        QVERIFY(!IsVideoDocument("mp4", {}, Custom));
        QVERIFY(IsVideoDocument("foo", {}, Custom));
    }

    void normalizationSettings()
    {
        QTemporaryDir Temp;
        const auto Path = ProfileConfig::FileName(Temp.path());
        auto Audio = hc::defaults::AudioPreview();
        const auto Load = [&] {
            const QJsonObject Data{{"schemaVersion", hc::defaults::Settings(true).value("schemaVersion")},
                                   {"general", QJsonObject{{"audioPreview", Audio}}}};
            return Write(Path, QJsonDocument(Data).toJson());
        };
        Audio["version"] = 3;
        Audio["normalize"] = false;
        Audio["normalizeMethod"] = "tagFirst";
        Audio["normalizeTarget"] = -14;
        Audio["normalizeScope"] = "album";
        Audio["normalizeNetwork"] = false;
        QVERIFY(Load());
        Repository Valid(Temp.path());
        Audio["version"] = 4;
        QCOMPARE(Valid.Read(Section::General).toObject()["audioPreview"].toObject(), Audio);
        Audio["normalize"] = "false";
        Audio["normalizeNetwork"] = 1;
        Audio["normalizeMethod"] = "tags";
        Audio["normalizeScope"] = true;
        for (auto Target : QJsonArray{-15, -14.5, "-18", false}) {
            Audio["normalizeTarget"] = Target;
            QVERIFY(Load());
            Repository Invalid(Temp.path());
            QCOMPARE(Invalid.Read(Section::General).toObject()["audioPreview"].toObject(), hc::defaults::AudioPreview());
            for (const auto* Key : {"normalize", "normalizeMethod", "normalizeScope", "normalizeTarget", "normalizeNetwork"})
                QVERIFY2(Invalid.Issues().contains(QString("general.audioPreview.") + Key), Key);
        }
    }
    void audioMenuMigration()
    {
        const auto Old = QStringLiteral("오디오 미리 듣기");
        const auto Name = QStringLiteral("오디오 도구");
        QVERIFY(hc::defaults::MenuBarDefaults().contains(Name.toUtf8()));
        for (const auto& Mode : QStringList{"stock", "edited", "moved", "deleted", "invalid"})
        {
            QTemporaryDir Temp;
            Repository Settings(Temp.path());
            const auto Path = hc::defaults::MenuBarFile(Temp.path());
            const auto Document = [&](const QString& Label) {
                QJsonArray Items;
                if (Mode != "deleted") Items.append(QJsonObject{{"id", "audio"}, {"label", Label}, {"items", QJsonArray{}}});
                const QJsonObject Menu{{"id", Mode == "moved" ? "file" : "tools"}, {"items", Items}};
                return QJsonDocument(QJsonObject{{"menus", QJsonArray{Menu}}}).toJson();
            };
            const auto Before = Mode == "invalid" ? QByteArray("{") : Document(Mode == "edited" ? Old + " " : Old);
            QVERIFY(Write(Path, Before));
            hc::audio::MigrateAudioMenu(Path, Settings);
            QCOMPARE(Bytes(Path), Mode == "stock" ? Document(Name) : Before);
            QCOMPARE(Settings.Read(Section::General).toObject()["menuMigrations"].toArray().contains("audio-tools-label-1"), Mode != "invalid");
            QVERIFY(Write(Path, Document(Old)));
            hc::audio::MigrateAudioMenu(Path, Settings);
            QCOMPARE(Bytes(Path), Document(Mode == "invalid" ? Name : Old));
        }
    }
    void soloSettings()
    {
        QTemporaryDir Temp;
        const auto Load = [&](const QJsonObject& Solo) {
            const QJsonObject Data{{"schemaVersion", hc::defaults::Settings(true).value("schemaVersion")}, {"general", QJsonObject{{"solo", Solo}}}};
            return Write(ProfileConfig::FileName(Temp.path()), QJsonDocument(Data).toJson());
        };
        auto Values = hc::defaults::Solo(); Values["columns"] = "same"; Values["autoOpen"] = QJsonArray{"tags"};
        QVERIFY(Load(Values));
        QCOMPARE(Repository(Temp.path()).Read(Section::General).toObject()["solo"].toObject(), Values);
        // 없는 값은 조용히 채우고, 잘못된 값만 기본값으로 고쳐 알린다.
        auto Missing = Values; Missing.remove("quickPlacement"); QVERIFY(Load(Missing));
        { Repository Settings(Temp.path()); QCOMPARE(Settings.Read(Section::General).toObject()["solo"].toObject(), Values); QVERIFY(Settings.Issues().filter("general.solo").isEmpty()); }
        QVERIFY(Load({{"version", 1}, {"rememberState", 1}, {"columns", "huge"}, {"quickPlacement", true}, {"autoOpen", QJsonArray{"unknown"}}}));
        {
            Repository Settings(Temp.path()); QCOMPARE(Settings.Read(Section::General).toObject()["solo"].toObject(), hc::defaults::Solo());
            for (const auto* Key : {"rememberState", "columns", "quickPlacement", "autoOpen"}) QVERIFY2(Settings.Issues().contains(QString("general.solo.") + Key), Key);
        }
        // 저장한 값이 없으면 기본값: 상태 기억 · 넓은 열 켬, 빠른 보기는 창 전체.
        const auto Base = hc::solo::ReadSettings({});
        QVERIFY(Base.rememberState_ && Base.wideColumns_ && !Base.previewBeside_ && Base.autoOpen_.isEmpty());
        const auto Read = hc::solo::ReadSettings({{"solo", QJsonObject{{"version", 1}, {"rememberState", false}, {"columns", "same"},
            {"quickPlacement", "beside"}, {"autoOpen", QJsonArray{"quickView", "quickView", "unknown", "terminal"}}}}});
        QVERIFY(!Read.rememberState_ && !Read.wideColumns_ && Read.previewBeside_);
        QCOMPARE(Read.autoOpen_, QStringList({"quickView", "terminal"}));
        // 모르는 값과 다른 버전의 값은 기본값으로 읽는다.
        const auto Wrong = hc::solo::ReadSettings({{"solo", QJsonObject{{"version", 1}, {"columns", "huge"}, {"quickPlacement", 3}}}});
        QVERIFY(Wrong.wideColumns_ && !Wrong.previewBeside_);
        QVERIFY(!hc::solo::ReadSettings({{"solo", QJsonObject{{"version", 2}, {"quickPlacement", "beside"}}}}).previewBeside_);
    }
    void tabSettings()
    {
        QTemporaryDir Temp;
        const auto Load = [&](const QJsonObject& General) {
            const QJsonObject Data{{"schemaVersion", hc::defaults::Settings(true).value("schemaVersion")}, {"general", General}};
            return Write(ProfileConfig::FileName(Temp.path()), QJsonDocument(Data).toJson());
        };
        // 단독 모드 설정에 있던 탭 두 번 누르기를 이어받는다.
        QVERIFY(Load({{"solo", QJsonObject{{"version", 1}, {"tabDoubleClick", false}}}}));
        { Repository Settings(Temp.path()); const auto Read = hc::tabs::ReadSettings(Settings.Read(Section::General).toObject()); QCOMPARE(Read.doubleClick_, QString("none")); QCOMPARE(Read.middleClick_, QString("close")); }
        QVERIFY(Load({{"solo", QJsonObject{{"version", 1}, {"tabDoubleClick", true}}}}));
        { Repository Settings(Temp.path()); QCOMPARE(hc::tabs::ReadSettings(Settings.Read(Section::General).toObject()).doubleClick_, QString("solo")); }
        // 잘못된 값만 기본값으로 고쳐 알린다.
        QVERIFY(Load({{"tabs", QJsonObject{{"version", 1}, {"afterClose", "nowhere"}, {"order", "recent"}, {"closedCount", 9999}, {"switcher", "yes"}}}}));
        {
            Repository Settings(Temp.path()); const auto Read = hc::tabs::ReadSettings(Settings.Read(Section::General).toObject());
            QCOMPARE(Read.afterClose_, QString("previous")); QCOMPARE(Read.order_, QString("recent")); QCOMPARE(Read.closedCount_, 20); QVERIFY(Read.switcher_ && !Read.openExisting_);
            for (const auto* Key : {"afterClose", "closedCount", "switcher"}) QVERIFY2(Settings.Issues().contains(QString("general.tabs.") + Key), Key);
            QVERIFY(!Settings.Issues().contains("general.tabs.order"));
        }
        // 다른 버전의 값은 읽지 않는다.
        QCOMPARE(hc::tabs::ReadSettings({{"tabs", QJsonObject{{"version", 2}, {"order", "recent"}}}}).order_, QString("position"));
    }
    void soloMenuMigration()
    {
        const auto Items = [](const QByteArray& Data) {
            QStringList Result;
            for (const auto& Menu : QJsonDocument::fromJson(Data).object()["menus"].toArray())
                if (Menu.toObject()["id"] == "show")
                    for (const auto& Item : Menu.toObject()["items"].toArray()) Result << (Item.toObject()["type"] == "separator" ? QString("-") : Item.toObject()["command"].toString());
            return Result;
        };
        const auto Fresh = Items(hc::defaults::MenuBarDefaults());
        for (const auto* Id : {"hc.panel.toggleSolo", "hc.panel.swapPosition", "hc.viewer.fullscreen"}) QCOMPARE(Fresh.count(Id), 1);
        for (const auto& Mode : QStringList{"stock", "partly", "invalid"}) {
            QTemporaryDir Temp; Repository Settings(Temp.path());
            const auto Path = hc::defaults::MenuBarFile(Temp.path());
            QJsonArray View{QJsonObject{{"id", "own"}, {"command", "hc.own"}, {"label", "own"}}, QJsonObject{{"id", "quick"}, {"command", "hc.viewer.quick"}, {"label", "quick"}}};
            if (Mode == "partly") View.append(QJsonObject{{"id", "mine"}, {"command", "hc.panel.swapPosition"}, {"label", "mine"}});
            const auto Old = Mode == "invalid" ? QByteArray("{") : QJsonDocument(QJsonObject{{"menus", QJsonArray{QJsonObject{{"id", "show"}, {"items", View}}}}}).toJson();
            QVERIFY(Write(Path, Old));
            hc::solo::MigrateViewMenu(Path, Settings);
            if (Mode == "invalid") { QCOMPARE(Bytes(Path), Old); continue; }
            const QStringList Added = Mode == "stock" ? QStringList{"hc.panel.toggleSolo", "hc.panel.swapPosition", "-"} : QStringList{"hc.panel.toggleSolo", "-"};
            const QStringList Kept = Mode == "stock" ? QStringList{"hc.own", "hc.viewer.quick", "hc.viewer.fullscreen"} : QStringList{"hc.own", "hc.viewer.quick", "hc.viewer.fullscreen", "hc.panel.swapPosition"};
            QCOMPARE(Items(Bytes(Path)), Added + Kept);
            // 사용자가 지운 뒤에는 다시 넣지 않는다.
            QVERIFY(Write(Path, Old));
            hc::solo::MigrateViewMenu(Path, Settings);
            QCOMPARE(Bytes(Path), Old);
        }
    }
    void audioPreviewMigratesDefaultExtensions_data()
    {
        QTest::addColumn<int>("Version");
        QTest::addColumn<QString>("Extensions");
        QTest::addColumn<QString>("Expected");
        const QString V1 = "mp3,m4a,aac,flac,wav,ogg,oga,opus,wma,ape,wv,aif,aiff,mka,mp2,ac3,dts,amr,caf,mpc,dsf,dff";
        const auto V2 = V1 + ",tak";
        const auto V3 = V2 + ",cue";
        const QString Custom = "flac,mp3";
        QTest::newRow("v1-default") << 1 << V1 << V3;
        QTest::newRow("v2-default") << 2 << V2 << V3;
        QTest::newRow("v3-default") << 3 << V3 << V3;
        QTest::newRow("v3-removed-cue") << 3 << V2 << V2;
        QTest::newRow("v1-custom") << 1 << Custom << Custom;
        QTest::newRow("v2-custom") << 2 << Custom << Custom;
        QTest::newRow("v2-removed-tak") << 2 << V1 << V1;
    }
    void audioPreviewMigratesDefaultExtensions()
    {
        QFETCH(int, Version);
        QFETCH(QString, Extensions);
        QFETCH(QString, Expected);
        const auto FileGroups = hc::defaults::DefaultFileGroups();
        QVERIFY(std::any_of(FileGroups.begin(), FileGroups.end(), [](const auto& Value) {
            const auto Group = Value.toObject();
            return Group["id"] == "default.audio" && Group["conditions"].toArray().at(0).toObject()["value"].toString().split(',').contains("tak");
        }));
        QTemporaryDir Temp; QVERIFY(Temp.isValid());
        const auto Path = ProfileConfig::FileName(Temp.path());
        const QJsonObject Audio{{"version", Version}, {"extensions", Extensions}, {"volume", 45}};
        const QJsonObject Original{{"schemaVersion", hc::defaults::Settings(true).value("schemaVersion")}, {"general", QJsonObject{{"audioPreview", Audio}}}};
        QVERIFY(Write(Path, QJsonDocument(Original).toJson()));
        Repository Settings(Temp.path());
        QVERIFY2(Settings.Writable(), qPrintable(Settings.Error()));
        auto General = Settings.Read(Section::General).toObject();
        auto Current = General["audioPreview"].toObject();
        QCOMPARE(Current["version"].toInt(), 4);
        QCOMPARE(Current["normalize"], QJsonValue(true));
        QCOMPARE(Current["normalizeNetwork"], QJsonValue(true));
        QCOMPARE(Current["normalizeMethod"], QJsonValue("measure"));
        QCOMPARE(Current["normalizeTarget"], QJsonValue(-16));
        QCOMPARE(Current["normalizeScope"], QJsonValue("auto"));
        QCOMPARE(Current["volume"].toInt(), 45);
        QCOMPARE(Current["extensions"].toString(), Expected);
        // Restoring an older list after migration must not re-add TAK or CUE.
        Current["extensions"] = Extensions;
        General["audioPreview"] = Current;
        QVERIFY(Settings.Put(Section::General, General));
        Repository Reload(Temp.path());
        QCOMPARE(Reload.Read(Section::General).toObject()["audioPreview"].toObject(), Current);
    }
    void filePanelDefaultMode()
    {
        QTemporaryDir Temp;
        Repository Fresh(Temp.path());
        const auto Mode = [](const Repository& Settings) {
            return Settings.Read(Section::General).toObject()["filePanel"].toObject()["defaultMode"].toString();
        };
        QCOMPARE(Mode(Fresh), QString("auto"));

        auto General = Fresh.Read(Section::General).toObject();
        for (const auto* SavedMode : {"one-line", "two-line", "thumbnails"}) {
            General["filePanel"] = QJsonObject{{"version", 1}, {"defaultMode", SavedMode}};
            QVERIFY(Fresh.Put(Section::General, General));
            Repository Reload(Temp.path());
            QCOMPARE(Mode(Reload), QString::fromLatin1(SavedMode));
        }
    }
    void updateCheckSchedule()
    {
        const auto Now = QDateTime::fromString("2026-10-27T12:00:00Z", Qt::ISODate);
        QVERIFY(Now.isValid());
        QCOMPARE(UpdateCheckIntervalDays({}), 7);
        QCOMPARE(UpdateCheckIntervalDays(QJsonObject{{"automaticCheck", false}}), 0);
        QVERIFY(!UpdateCheckDue(QJsonObject{{"automaticCheck", false}}, Now));
        QVERIFY(UpdateCheckDue({}, Now));
        for (const int Days : {0, 1, 7, 30}) {
            QJsonObject Update{{"checkIntervalDays", Days}, {"automaticCheck", false}};
            QCOMPARE(UpdateCheckIntervalDays(Update), Days);
            Update["lastAttemptUtc"] = Now.addSecs(-qint64(Days) * 86400 + 1).toString(Qt::ISODate);
            QVERIFY(!UpdateCheckDue(Update, Now));
            Update["lastAttemptUtc"] = Now.addSecs(-qint64(Days) * 86400).toString(Qt::ISODate);
            QCOMPARE(UpdateCheckDue(Update, Now), Days != 0);
            Update["lastAttemptUtc"] = "invalid";
            QCOMPARE(UpdateCheckDue(Update, Now), Days != 0);
            Update["lastAttemptUtc"] = Now.addDays(1).toString(Qt::ISODate);
            QCOMPARE(UpdateCheckDue(Update, Now), Days != 0);
        }
        QTemporaryDir Directory; Repository Settings(Directory.path());
        auto General = Settings.Read(Section::General).toObject();
        const QJsonObject Legacy{{"automaticCheck", false}, {"lastAttemptUtc", "2026-10-26T00:00:00Z"}, {"skippedVersion", "2026.10.28.1"}, {"future", 42}};
        General["update"] = Legacy; QVERIFY(Settings.Put(Section::General, General));
        Repository Reload(Directory.path()); QCOMPARE(Reload.Read(Section::General).toObject()["update"].toObject(), Legacy);
        for (const int Days : {0, 1, 7, 30}) {
            auto Update = Legacy; Update["checkIntervalDays"] = Days; General["update"] = Update;
            QVERIFY(Reload.Put(Section::General, General));
            Repository Saved(Directory.path()); QCOMPARE(Saved.Read(Section::General).toObject()["update"].toObject(), Update);
            QCOMPARE(UpdateCheckIntervalDays(Update), Days);
        }
        const auto SavedBytes = Bytes(Reload.FileName());
        for (const auto Invalid : {QJsonValue(-1), QJsonValue(2), QJsonValue(1.5), QJsonValue("7"), QJsonValue(true)}) {
            auto Update = Legacy; Update["checkIntervalDays"] = Invalid; General["update"] = Update;
            Reload.BeginEdit(); QVERIFY(Reload.Put(Section::General, General)); QVERIFY(!Reload.Commit()); Reload.DiscardEdit();
            QCOMPARE(Bytes(Reload.FileName()), SavedBytes);
        }
    }
    void productDefaultsAndUserOverrides()
    {
        QTemporaryDir Temp; Repository Fresh(Temp.path());
        QCOMPARE(Fresh.Object(), hc::defaults::Settings());
        QVERIFY(!Fresh.Exists()); QVERIFY(!QFileInfo::exists(Fresh.FileName()));
        QCOMPARE(Fresh.Read(Section::General).toObject()["showMainToolbar"], QJsonValue(false));
        auto ToolbarGeneral = Fresh.Read(Section::General).toObject(); ToolbarGeneral["showMainToolbar"] = true;
        QVERIFY(Fresh.Put(Section::General, ToolbarGeneral));
        Repository ToolbarReload(Temp.path()); QVERIFY(ToolbarReload.Read(Section::General).toObject()["showMainToolbar"].toBool());
        const QJsonObject Group{{"id", "custom.text"}, {"name", "사용자 문서"}, {"enabled", true}, {"join", "any"},
            {"conditions", QJsonArray{QJsonObject{{"type", "extension"}, {"op", "in"}, {"value", "txt"}}}},
            {"light", QJsonObject{{"foreground", "#123456"}}}, {"dark", QJsonObject{{"foreground", "#abcdef"}}}, {"autoDark", false}};
        const QJsonObject Rules{{"version", 2}, {"mode", "merge"}, {"groups", QJsonArray{Group}}};
        const QJsonArray FileSets{QJsonObject{{"name", "사용자 집합"}, {"extensions", QJsonArray{"txt"}}}};
        QVERIFY(Fresh.Put(Section::FileSets, FileSets));
        QVERIFY(Fresh.Put(Section::Options, QJsonObject{{"copyVerify", true}, {"fileColorRules", Rules}}));
        QVERIFY(Fresh.Put(Section::Shortcuts, QJsonObject{{"F5", QJsonValue::Null}, {"Alt+C", "hc.file.copy"}}));
        auto Partial = Fresh.Object(); auto General = Partial["general"].toObject();
        General.remove("shortcutPreset"); General.remove("showFunctionBar"); General.remove("showMainToolbar"); General["thumbnails"] = QJsonObject{{"version", 99}, {"future", true}};
        Partial["general"] = General; const auto Original = QJsonDocument(Partial).toJson();
        QVERIFY(Write(Fresh.FileName(), Original)); Repository Reload(Temp.path());
        QCOMPARE(Reload.Read(Section::General).toObject()["shortcutPreset"].toString(), QString(hc::defaults::ExistingShortcutPreset));
        QVERIFY(Reload.Read(Section::General).toObject()["showFunctionBar"].toBool());
        QCOMPARE(Reload.Read(Section::General).toObject()["showMainToolbar"], QJsonValue(false));
        QCOMPARE(Reload.Read(Section::General).toObject()["thumbnails"], General["thumbnails"]);
        QCOMPARE(Reload.Read(Section::FileSets).toArray(), FileSets);
        QCOMPARE(Reload.Read(Section::Options).toObject()["fileColorRules"].toObject(), Rules);
        QVERIFY(Reload.Read(Section::Options).toObject()["copyVerify"].toBool());
        QCOMPARE(Reload.Read(Section::Options).toObject()["jobNotification"], hc::defaults::Options()["jobNotification"]);
        QVERIFY(Reload.Read(Section::Shortcuts).toObject()["F5"].isNull());
        QCOMPARE(Bytes(Fresh.FileName()), Original);
        QVERIFY(Reload.Put(Section::FileSets, QJsonArray{}));
        QVERIFY(Reload.Put(Section::Options, QJsonObject{{"fileColorRules", QJsonObject{{"version", 2}, {"mode", "first"}, {"groups", QJsonArray{}}}}}));
        Repository Empty(Temp.path()); QVERIFY(Empty.Read(Section::FileSets).toArray().isEmpty());
        QVERIFY(Empty.Read(Section::Options).toObject()["fileColorRules"].toObject()["groups"].toArray().isEmpty());
    }
    void r8CopyDefaultsPersistenceAndValidation()
    {
        QTemporaryDir Temp; Repository Settings(Temp.path());
        const QJsonObject Options{{"copyMetadata", false}, {"copyVerify", true}, {"copyAcl", true}, {"copyStreams", true}, {"copyPattern", "*.txt; 한글?.bin"}, {"copySpeedMiB", 8}};
        QVERIFY(Settings.Put(Section::Options, Options)); const auto Saved = Bytes(Settings.FileName()); Repository Reload(Temp.path()); for (auto It = Options.cbegin(); It != Options.cend(); ++It) QCOMPARE(Reload.Read(Section::Options).toObject()[It.key()], It.value());
        Reload.BeginEdit(); auto Invalid = Options; Invalid["copySpeedMiB"] = -1; QVERIFY(Reload.Put(Section::Options, Invalid)); QVERIFY(!Reload.Commit()); QCOMPARE(Bytes(Settings.FileName()), Saved); Reload.DiscardEdit();
        Reload.BeginEdit(); Invalid = Options; Invalid["copyPattern"] = "*.txt;"; QVERIFY(Reload.Put(Section::Options, Invalid)); QVERIFY(!Reload.Commit()); QCOMPARE(Bytes(Settings.FileName()), Saved); Reload.DiscardEdit();
        auto Document = Settings.Object(); Invalid = Options; Invalid["copyVerify"] = "true"; Invalid["copyPattern"] = "../*"; Invalid["copySpeedMiB"] = 1.5; Document["options"] = Invalid;
        const auto Broken = QJsonDocument(Document).toJson(); QVERIFY(Write(Settings.FileName(), Broken)); QVERIFY(Reload.Reload()); QVERIFY(!Reload.Issues().isEmpty());
        const auto Repaired = Reload.Read(Section::Options).toObject(); QVERIFY(!Repaired["copyVerify"].toBool()); QCOMPARE(Repaired["copyPattern"].toString(), QString("*")); QCOMPARE(Repaired["copySpeedMiB"].toInt(), 0); QCOMPARE(Bytes(Settings.FileName()), Broken);
    }

    void laboratoryRecoverySetting()
    {
        QTemporaryDir Directory; Repository Settings(Directory.path());
        QVERIFY(!Settings.Read(Section::Options).toObject()["enableJobRecovery"].toBool(false));
        auto Options=Settings.Read(Section::Options).toObject(); Options["enableJobRecovery"]=true;
        Settings.BeginEdit(); QVERIFY(Settings.Put(Section::Options,Options)); Settings.DiscardEdit();
        QVERIFY(!Settings.Read(Section::Options).toObject()["enableJobRecovery"].toBool(false));
        QVERIFY(Settings.Put(Section::Options,Options)); Repository Reload(Directory.path()); QVERIFY(Reload.Read(Section::Options).toObject()["enableJobRecovery"].toBool());
        Reload.BeginEdit(); Options["enableJobRecovery"]="true"; QVERIFY(Reload.Put(Section::Options,Options)); QVERIFY(!Reload.Commit()); Reload.DiscardEdit();
        Options["enableJobRecovery"]=false; QVERIFY(Reload.Put(Section::Options,Options)); Repository Off(Directory.path()); QVERIFY(!Off.Read(Section::Options).toObject()["enableJobRecovery"].toBool(true));
    }
    void slowClickRenameSetting()
    {
        QTemporaryDir Directory; Repository Settings(Directory.path());
        QVERIFY(Settings.Read(Section::Options).toObject()["renameOnSlowClick"].toBool());
        auto Options = Settings.Read(Section::Options).toObject(); Options["renameOnSlowClick"] = false;
        QVERIFY(Settings.Put(Section::Options, Options)); Repository Reload(Directory.path());
        QVERIFY(!Reload.Read(Section::Options).toObject()["renameOnSlowClick"].toBool(true));
        Reload.BeginEdit(); Options["renameOnSlowClick"] = "false"; QVERIFY(Reload.Put(Section::Options, Options));
        QVERIFY(!Reload.Commit()); Reload.DiscardEdit();
        auto Document = Reload.Object(); Document["options"] = Options;
        const auto Broken = QJsonDocument(Document).toJson(); QVERIFY(Write(Reload.FileName(), Broken));
        QVERIFY(Reload.Reload()); QVERIFY(!Reload.Issues().isEmpty());
        QVERIFY(Reload.Read(Section::Options).toObject()["renameOnSlowClick"].toBool());
        QCOMPARE(Bytes(Reload.FileName()), Broken);
    }
    void fileWriteSettings_data()
    {
        QTest::addColumn<QString>("Key");
        QTest::newRow("delayed-writes") << "delayedFileWrites";
        QTest::newRow("server-side-copy") << "serverSideCopy";
    }
    void fileWriteSettings()
    {
        QFETCH(QString, Key);
        QTemporaryDir Directory; Repository Settings(Directory.path());
        QVERIFY(hc::defaults::DefaultValue("options/" + Key).toBool());
        QVERIFY(Settings.Read(Section::Options).toObject()[Key].toBool(true));
        auto Options=Settings.Read(Section::Options).toObject(); Options[Key]=false;
        Settings.BeginEdit(); QVERIFY(Settings.Put(Section::Options,Options)); Settings.DiscardEdit();
        QVERIFY(Settings.Read(Section::Options).toObject()[Key].toBool(true));
        QVERIFY(Settings.Put(Section::Options,Options)); Repository Reload(Directory.path());
        QVERIFY(!Reload.Read(Section::Options).toObject()[Key].toBool(true));
        Reload.BeginEdit(); Options[Key]="false"; QVERIFY(Reload.Put(Section::Options,Options)); QVERIFY(!Reload.Commit()); Reload.DiscardEdit();
        Options[Key]=true; QVERIFY(Reload.Put(Section::Options,Options));
        Repository On(Directory.path()); QVERIFY(On.Read(Section::Options).toObject()[Key].toBool(false));
    }
    void laboratoryProgressSetting()
    {
        QTemporaryDir Directory; Repository Settings(Directory.path());
        QVERIFY(!Settings.Read(Section::Options).toObject()["saveJobProgress"].toBool(false));
        auto Options=Settings.Read(Section::Options).toObject(); Options["saveJobProgress"]=true;
        Settings.BeginEdit(); QVERIFY(Settings.Put(Section::Options,Options)); QVERIFY(!Settings.CommittedObject()["options"].toObject()["saveJobProgress"].toBool(false));
        Settings.DiscardEdit(); QVERIFY(!Settings.Read(Section::Options).toObject()["saveJobProgress"].toBool(false));
        QVERIFY(Settings.Put(Section::Options,Options)); Repository Reload(Directory.path()); QVERIFY(Reload.Read(Section::Options).toObject()["saveJobProgress"].toBool());
        Reload.BeginEdit(); Options["saveJobProgress"]="true"; QVERIFY(Reload.Put(Section::Options,Options)); QVERIFY(!Reload.Commit()); Reload.DiscardEdit();
        Options["saveJobProgress"]=false; QVERIFY(Reload.Put(Section::Options,Options)); Repository Off(Directory.path()); QVERIFY(!Off.Read(Section::Options).toObject()["saveJobProgress"].toBool(true));
    }
    void laboratoryDetailsSetting()
    {
        QTemporaryDir Directory; Repository Settings(Directory.path());
        QVERIFY(!Settings.Read(Section::Options).toObject()["showJobDetails"].toBool(true));
        auto Options=Settings.Read(Section::Options).toObject(); Options["showJobDetails"]=true;
        Settings.BeginEdit(); QVERIFY(Settings.Put(Section::Options,Options)); Settings.DiscardEdit();
        QVERIFY(!Settings.CommittedObject()["options"].toObject()["showJobDetails"].toBool(true));
        QVERIFY(Settings.Put(Section::Options,Options)); Repository Reload(Directory.path());
        QVERIFY(Reload.Read(Section::Options).toObject()["showJobDetails"].toBool());
        QVERIFY(!Reload.Read(Section::Options).toObject()["enableJobRecovery"].toBool());
        Reload.BeginEdit(); Options["showJobDetails"]="true"; QVERIFY(Reload.Put(Section::Options,Options)); QVERIFY(!Reload.Commit()); Reload.DiscardEdit();
    }
    void jobConcurrencyBoundsAndDefaults()
    {
        QTemporaryDir Temp; Repository Settings(Temp.path());
        QCOMPARE(Settings.Read(Section::Options).toObject()["jobConcurrency"].toInt(), hc::product::jobConcurrencyDefault);
        auto Options = Settings.Read(Section::Options).toObject();
        for (int Limit = hc::product::jobConcurrencyMin; Limit <= hc::product::jobConcurrencyMax; ++Limit) {
            Options["jobConcurrency"] = Limit; QVERIFY(Settings.Put(Section::Options, Options));
            Repository Reload(Temp.path()); QCOMPARE(Reload.Read(Section::Options).toObject()["jobConcurrency"].toInt(), Limit);
        }
        for (const auto& Invalid : {QJsonValue(hc::product::jobConcurrencyMin - 1), QJsonValue(hc::product::jobConcurrencyMax + 1),
                 QJsonValue(-1), QJsonValue(1.5), QJsonValue("4"), QJsonValue(true), QJsonValue(QJsonValue::Null)}) {
            auto Next = Options; Next["jobConcurrency"] = Invalid;
            Settings.BeginEdit(); QVERIFY(Settings.Put(Section::Options, Next)); QVERIFY(!Settings.Commit()); Settings.DiscardEdit();
            QCOMPARE(Settings.Read(Section::Options).toObject()["jobConcurrency"].toInt(), hc::product::jobConcurrencyMax);
        }
        // A saved value from an older installation remains authoritative.
        Options["jobConcurrency"] = 2; QVERIFY(Settings.Put(Section::Options, Options));
        Repository Reload(Temp.path()); QCOMPARE(Reload.Read(Section::Options).toObject()["jobConcurrency"].toInt(), 2);
    }
    void r13OptionsPersistenceAndValidation()
    {
        QTemporaryDir Temp; Repository Settings(Temp.path()); const auto General = Settings.Read(Section::General).toObject(); auto Next = General; Next["singleInstance"] = true; Next["newTabPosition"] = "right";
        QVERIFY(Settings.Put(Section::General, Next)); const QJsonObject Options{{"deleteToRecycle", false}, {"jobNotification", "sound"}, {"queueInsertion", "first"}, {"jobConcurrency", 1}};
        QVERIFY(Settings.Put(Section::Options, Options)); Repository Reload(Temp.path()); QCOMPARE(Reload.Object(), Settings.Object());
        Reload.BeginEdit(); auto Invalid = Options; Invalid["jobConcurrency"] = 1.5; QVERIFY(Reload.Put(Section::Options, Invalid)); QCOMPARE(Reload.CommittedObject(), Settings.Object()); QVERIFY(!Reload.Commit()); Reload.DiscardEdit();
        Reload.BeginEdit(); auto BadGeneral = Next; BadGeneral["newTabPosition"] = "unknown"; QVERIFY(Reload.Put(Section::General, BadGeneral)); QVERIFY(!Reload.Commit()); Reload.DiscardEdit();
        Reload.BeginEdit(); Invalid = Options; Invalid["jobNotification"] = "unknown"; QVERIFY(Reload.Put(Section::Options, Invalid)); QVERIFY(!Reload.Commit()); Reload.DiscardEdit();
        Reload.BeginEdit(); Invalid = Options; Invalid["queueInsertion"] = "unknown"; QVERIFY(Reload.Put(Section::Options, Invalid)); QVERIFY(!Reload.Commit()); Reload.DiscardEdit();
        Reload.BeginEdit(); Invalid = Options; Invalid["deleteToRecycle"] = "true"; QVERIFY(Reload.Put(Section::Options, Invalid)); QVERIFY(!Reload.Commit()); Reload.DiscardEdit();
    }

    void directoryRefreshSettings()
    {
        QTemporaryDir Directory; Repository Settings(Directory.path());
        auto General = Settings.Read(Section::General).toObject();
        auto Refresh = General["refresh"].toObject();
        QVERIFY(!Refresh["fallbackEnabled"].toBool(true)); QCOMPARE(Refresh["fallbackSeconds"].toInt(), 15);
        Refresh["fallbackEnabled"] = true; Refresh["fallbackSeconds"] = 42; Refresh["excludedDrives"] = "D:;E:";
        General["refresh"] = Refresh;
        Settings.BeginEdit(); QVERIFY(Settings.Put(Section::General, General)); Settings.DiscardEdit();
        QVERIFY(!Settings.Read(Section::General).toObject()["refresh"].toObject()["fallbackEnabled"].toBool(true));
        QVERIFY(Settings.Put(Section::General, General)); Repository Reload(Directory.path());
        QCOMPARE(Reload.Read(Section::General).toObject()["refresh"].toObject(), Refresh);
        for (double Invalid : {0.0, 86401.0, 1.5}) {
            auto Bad = General; auto Value = Refresh; Value["fallbackSeconds"] = Invalid; Bad["refresh"] = Value;
            Reload.BeginEdit(); QVERIFY(Reload.Put(Section::General, Bad)); QVERIFY(!Reload.Commit()); Reload.DiscardEdit();
        }
        auto Bad = General; Refresh["fallbackEnabled"] = "true"; Bad["refresh"] = Refresh;
        Reload.BeginEdit(); QVERIFY(Reload.Put(Section::General, Bad)); QVERIFY(!Reload.Commit()); Reload.DiscardEdit();
    }
    void paths()
    {
        const auto Executable = QDir::currentPath() + "/bin";
        const auto User = QDir::currentPath() + "/user";
        QCOMPARE(ConfigPaths::Resolve({"app"}, Executable, User).directory_, Executable);
        QCOMPARE(ConfigPaths::Resolve({"app"}, Executable, User).legacy_, QStringList({User, Executable + "/config"}));
        QCOMPARE(ConfigPaths::Resolve({"app","--portable"}, Executable, User).directory_, Executable);
        QCOMPARE(ConfigPaths::Resolve({"app","--portable"}, Executable, User).legacy_, QStringList({Executable + "/config", User}));
        QCOMPARE(ConfigPaths::Resolve({"app","--portable","--config-dir",User}, Executable).directory_, User);
        QVERIFY(ConfigPaths::Resolve({"app","--portable","--config-dir",User}, Executable).legacy_.isEmpty());
        QCOMPARE(ConfigPaths::Resolve({"app","--config-dir=" + User}, Executable).directory_, User);
        QVERIFY(ConfigPaths::Resolve({"app"}, Executable, User, true).legacy_.isEmpty());
        QVERIFY(!ConfigPaths::Resolve({"app","--config-dir"}, Executable).error_.isEmpty());
        QVERIFY(!ConfigPaths::Resolve({"app","--config-dir="}, Executable).error_.isEmpty());
        QVERIFY(!ConfigPaths::Resolve({"app","--config-dir=x","--config-dir=y"}, Executable).error_.isEmpty());
    }
    void firstRunIgnoresIni()
    {
        QTemporaryDir Temp; QVERIFY(Temp.isValid());
        const QByteArray Ini("[Configuration]\r\nSizeInHeader=9\r\n[ListerPlugins]\r\nCount=1\r\n0_Path=evil.wlx64\r\n");
        QVERIFY(Write(Temp.filePath("HyperCommander.ini"), Ini));
        Repository Settings(Temp.path()); QVERIFY(Settings.Writable()); QVERIFY(!Settings.Exists());
        QCOMPARE(Settings.SizeStyle(true), SizeFormats().indexOf("adaptive2")); QVERIFY(Settings.Plugins("wlx").isEmpty());
        const auto Appearance = Settings.Read(Section::Appearance).toObject();
        QCOMPARE(Appearance, hc::defaults::Appearance());
        QVERIFY(!QFileInfo::exists(Settings.FileName())); QCOMPARE(Bytes(Temp.filePath("HyperCommander.ini")), Ini);
        QCOMPARE(Settings.Read(Section::General).toObject()["shortcutPreset"].toString(), QString(hc::defaults::FreshShortcutPreset));
        QVERIFY(Settings.Commit()); Repository Reload(Temp.path()); QCOMPARE(Reload.Object(), Settings.Object());
    }
    void nativeObjectsAndUnicodeRoundTrip()
    {
        QTemporaryDir Temp; Repository Settings(Temp.path()); Settings.BeginEdit();
        const QJsonObject Favorite{{"name",QString::fromUtf8("한글 즐겨찾기")},{"command","cd C:/long path"},{"path","C:/"}};
        QVERIFY(Settings.Put(Section::Favorites, QJsonObject{{"drivesOn","top"},{"items",QJsonArray{Favorite}}}));
        QVERIFY(Settings.SetPlugins("wcx", QJsonArray{QJsonObject{{"path","C:/plugin.wcx64"},{"hostEnabled",true},{"hostReviewed",QJsonObject{{"id","reviewed"}}}}}));
        QVERIFY(Settings.Put(Section::Shortcuts, QJsonObject{{"Ctrl+Alt+F8","cm_Copy"},{"F5",QJsonValue::Null}}));
        QVERIFY(!QFileInfo::exists(Settings.FileName())); QVERIFY(Settings.Commit());
        Repository Reload(Temp.path()); QCOMPARE(Reload.Object(), Settings.Object());
        QVERIFY(Reload.Plugins("wcx")[0].toObject()["hostReviewed"].isObject());
        QVERIFY(Reload.Plugins("wcx")[0].toObject()["hostEnabled"].isBool());
        QVERIFY(Reload.Read(Section::Automation).isObject());
        QCOMPARE(Reload.Read(Section::Favorites).toObject()["items"].toArray()[0].toObject()["name"].toString(), QString::fromUtf8("한글 즐겨찾기"));
    }
    void cancelAndApply()
    {
        QTemporaryDir Temp; Repository Settings(Temp.path()); Settings.BeginEdit();
        Settings.Put(Section::Shortcuts, QJsonObject{{"F8","cm_Copy"}}); Settings.DiscardEdit();
        QVERIFY(Settings.Read(Section::Shortcuts).toObject().isEmpty()); QVERIFY(!Settings.Exists());
        Settings.BeginEdit(); Settings.Put(Section::Shortcuts,QJsonObject{{"F8","cm_Copy"}}); QVERIFY(Settings.Commit());
        Settings.Put(Section::Shortcuts,QJsonObject{}); Settings.DiscardEdit();
        QCOMPARE(Settings.Read(Section::Shortcuts).toObject()["F8"].toString(), QString("cm_Copy"));
    }
    void areaFontModes()
    {
        QTemporaryDir Temp;
        Repository Store(Temp.path());
        const auto Read = [&] { return Store.Read(Section::Appearance).toObject()["fonts"].toObject(); };
        QCOMPARE(Read()["areas"].toObject(), hc::defaults::FontAreas());
        QCOMPARE(Read()["list"].toObject()["mode"].toString(), "custom");
        QCOMPARE(Read()["menu"].toObject()["mode"].toString(), "screen");
        auto Fonts = Read();
        const auto Load = [&] {
            auto Root = Store.Object();
            Root["appearance"] = QJsonObject{{"fonts", Fonts}};
            QVERIFY(Write(Store.FileName(), QJsonDocument(Root).toJson()));
            QVERIFY(Store.Reload());
        };
        for (const auto Delta : {-5, -4, 0, 4, 5}) {
            Fonts["menu"] = QJsonObject{{"family", "Malgun Gothic"}, {"pixelSize", 15 + Delta}};
            Load();
            const auto Menu = Read()["menu"].toObject();
            QCOMPARE(Menu["mode"].toString(), qAbs(Delta) <= 4 ? "screen" : "custom");
            QCOMPARE(Menu["offset"].toInt(), qAbs(Delta) <= 4 ? Delta : 0);
        }
        Fonts["menu"] = QJsonObject{{"family", "Segoe UI"}, {"pointSize", 11}};
        Load();
        QCOMPARE(Read()["menu"].toObject()["mode"].toString(), "custom");
        Fonts["menu"] = QJsonObject{{"mode", "bad"}, {"offset", 5}};
        Fonts["list"] = QJsonObject{{"mode", "bad"}};
        Fonts["areas"] = QJsonObject{{"code", "bad"}, {"systemGrid", 123}, {"future", true}};
        Load();
        for (const auto* Key : {"menu.mode", "menu.offset", "list.mode", "areas.code", "areas.systemGrid"})
            QVERIFY(Store.Issues().contains(QString("appearance.fonts.") + Key));
        QCOMPARE(Read()["areas"].toObject()["code"].toString(), "mono");
        Fonts = Read();
        for (const int Px : {10, 18, 32}) {
            const int Offset = Px == 10 ? -4 : 4;
            Fonts["dialog"] = QJsonObject{{"family", "Segoe UI"}, {"pixelSize", Px}};
            Fonts["menu"] = QJsonObject{{"mode", "screen"}, {"offset", Offset}};
            Fonts["list"] = QJsonObject{{"mode", "screen"}};
            QVERIFY(Store.Put(Section::Appearance, QJsonObject{{"fonts", Fonts}}));
            QVERIFY(Store.Reload());
            QVERIFY(Read()["areas"].toObject()["future"].toBool());
            for (const auto* Key : {"list", "menu"}) {
                const auto Record = Read()[Key].toObject();
                const int Actual = Px + (QString(Key) == "menu" ? Offset : 0);
                QCOMPARE(Record["family"].toString(), "Segoe UI");
                QCOMPARE(Record["pixelSize"].toInt(), Actual);
                QCOMPARE(Record["pointSize"].toInt(), hc::defaults::FontPointSize(Actual));
            }
        }
    }
    void displayFontPixels()
    {
        QTemporaryDir Temp; Repository Settings(Temp.path());
        const auto Check = [&](const QString& Role, QJsonObject Font, int Px, int Pt, bool Invalid = false) {
            auto Object = Settings.Object();
            Font["family"] = "Malgun Gothic";
            Font["future"] = 7;
            Object["appearance"] = QJsonObject{{"fonts", QJsonObject{{Role, Font}}}};
            QVERIFY(Write(Settings.FileName(), QJsonDocument(Object).toJson()));
            QVERIFY(Settings.Reload());
            QCOMPARE(Settings.Issues().contains("appearance.fonts." + Role + ".pixelSize"), Invalid);
            QVERIFY(Settings.Commit());
            const auto Record = QJsonDocument::fromJson(Bytes(Settings.FileName())).object()["appearance"].toObject()["fonts"].toObject()[Role].toObject();
            QCOMPARE(Record["pixelSize"].toInt(), Px);
            QCOMPARE(Record["pointSize"].toInt(), Pt);
            QCOMPARE(Record["future"].toInt(), 7);
            QVERIFY(Settings.Reload());
            QCOMPARE(Settings.Read(Section::Appearance).toObject()["fonts"].toObject()[Role].toObject(), Record);
        };
        Check("dialog", {{"pointSize", 11}}, 15, 11);
        Check("list", {{"pointSize", 16}}, 21, 16);
        Check("menu", {{"pointSize", 9}}, 12, 9);
        Check("dialog", {{"pixelSize", 18}, {"pointSize", 14}}, 18, 14);
        Check("dialog", {{"pixelSize", 18}, {"pointSize", 11}}, 15, 11);
        Check("dialog", {{"pixelSize", 10}}, 10, 8);
        Check("list", {{"pixelSize", 48}}, 48, 36);
        Check("list", {{"pixelSize", 49}}, 21, 16, true);
        Check("menu", {{"pixelSize", 33}}, 12, 9, true);
        Check("dialog", {{"pixelSize", 9}}, 12, 9, true);
        Check("dialog", {{"pointSize", 6}}, 12, 9, true);
    }
    void customAreaFonts()
    {
        // 직접 지정 영역은 fonts.<영역> 레코드를 쓰고, 범위 밖 크기는 버리지 않고 끝값으로 맞춘다.
        QTemporaryDir Temp; Repository Settings(Temp.path());
        const auto Check = [&](const QString& Area, QJsonObject Font, const QString& Family, int Px, bool Issue) {
            auto Object = Settings.Object();
            QJsonObject Fonts{{"areas", QJsonObject{{Area, "custom"}}}};
            if (!Font.isEmpty()) Fonts[Area] = Font;
            Object["appearance"] = QJsonObject{{"fonts", Fonts}};
            QVERIFY(Write(Settings.FileName(), QJsonDocument(Object).toJson()));
            QVERIFY(Settings.Reload());
            const auto Stored = Settings.Read(Section::Appearance).toObject()["fonts"].toObject();
            QCOMPARE(Stored["areas"].toObject()[Area].toString(), QString("custom"));
            QCOMPARE(Stored[Area].toObject()["family"].toString(), Family);
            QCOMPARE(Stored[Area].toObject()["pixelSize"].toInt(), Px);
            QCOMPARE(Stored[Area].toObject()["pointSize"].toInt(), hc::defaults::FontPointSize(Px));
            QCOMPARE(Settings.Issues().contains("appearance.fonts." + Area + ".pixelSize"), Issue);
            QVERIFY(!Settings.Issues().contains("appearance.fonts.areas." + Area));
        };
        Check("header", {{"family", "Consolas"}, {"pixelSize", 26}, {"pointSize", 20}}, "Consolas", 26, false);
        Check("header", {{"family", "Consolas"}, {"pixelSize", 60}}, "Consolas", 48, true);
        Check("otherColumns", {{"family", "Consolas"}, {"pixelSize", 9}, {"pointSize", 7}}, "Consolas", 9, false);
        Check("thumbnailCaption", {{"family", "Segoe UI"}, {"pixelSize", 40}}, "Segoe UI", 28, true);
        Check("thumbnailCaption", {{"family", "Segoe UI"}, {"pixelSize", 2}}, "Segoe UI", 6, true);
        Check("systemGrid", {{"family", "Segoe UI"}, {"pointSize", 30}}, "Segoe UI", 40, true);
        Check("code", {{"family", "Consolas"}, {"pixelSize", 4}}, "Consolas", 8, true);
        Check("documentChrome", {{"family", "Segoe UI"}, {"pixelSize", 40}}, "Segoe UI", 32, true);
        // 레코드가 없거나 글꼴 이름이 비면 그 영역의 기본 글꼴(기본 설정에서 자동으로 쓰던 값)로 채운다.
        Check("code", {}, hc::defaults::MonoFontFamily, hc::defaults::MonoFontPx, true);
        Check("thumbnailCaption", {{"family", ""}, {"pixelSize", 14}, {"pointSize", 11}}, "D2Coding ligature", 14, false);
        QVERIFY(Settings.Issues().contains("appearance.fonts.thumbnailCaption.family"));
        // 범위는 그 영역의 자동 방식이 낼 수 있는 크기다.
        for (const auto& [Area, Min, Max] : QList<std::tuple<QString, int, int>>{{"header", 10, 48}, {"otherColumns", 9, 48},
                 {"thumbnailCaption", 6, 28}, {"systemGrid", 10, 48}, {"code", 8, 32}, {"documentChrome", 10, 32}}) {
            QCOMPARE(hc::defaults::MinFontPx(Area), Min);
            QCOMPARE(hc::defaults::MaxFontPx(Area), Max);
        }
        QCOMPARE(hc::defaults::MinFontPx("list"), 10);
        QCOMPARE(hc::defaults::MaxFontPx("list"), 48);
        QCOMPARE(hc::defaults::MaxFontPx("dialog"), 32);
        QCOMPARE(hc::defaults::MinFontPx("mono"), 8);
    }
    void selectedSchemeMigratesDisplayPreferences()
    {
        QTemporaryDir Temp; Repository Settings(Temp.path());
        auto Root = Settings.Object();
        const QJsonObject Selected{{"dark", true}, {"inverseCursor", true},
            {"fonts", QJsonObject{{"menu", QJsonObject{{"family", "Segoe UI"}, {"pointSize", 12}}},
                {"list", QJsonObject{{"family", ""}, {"pointSize", -2}}}}},
            {"fileSets", QJsonObject{{"text", QJsonObject{{"foreground", "#232323"}}}}}};
        const QJsonObject Schemes{{"other", QJsonObject{}}, {"selected-one", Selected}};
        Root["appearance"] = QJsonObject{{"selected", "selected-one"}, {"schemes", Schemes}};
        auto General = Root["general"].toObject();
        General["themeMode"] = QString();
        Root["general"] = General;
        const auto Original = QJsonDocument(Root).toJson();
        QVERIFY(Write(Settings.FileName(), Original));
        QVERIFY(Settings.Reload());
        const auto Appearance = Settings.Read(Section::Appearance).toObject();
        QCOMPARE(Settings.Read(Section::General).toObject()["themeMode"].toString(), QString("dark"));
        QVERIFY(Appearance["inverseCursor"].toBool());
        auto Menu = Selected["fonts"].toObject()["menu"].toObject();
        Menu["pixelSize"] = 16;
        Menu["mode"] = "custom";
        Menu["offset"] = 0;
        QCOMPARE(Appearance["fonts"].toObject()["menu"].toObject(), Menu);
        QCOMPARE(Appearance["fonts"].toObject()["list"], hc::defaults::FontDefaults("list"));
        QCOMPARE(Appearance["schemes"].toObject(), Schemes);
        QVERIFY(!Settings.Issues().isEmpty());
        QCOMPARE(Bytes(Settings.FileName()), Original);
        QVERIFY(Settings.Commit());
        Repository Restart(Temp.path());
        QCOMPARE(Restart.Read(Section::Appearance).toObject(), Appearance);
    }
    void corruptAndFutureAreProtected()
    {
        QTemporaryDir Temp;
        for (const auto& Data : {QByteArray("{broken"),QByteArray("[]"),QByteArray("{\"schemaVersion\":2}"),QByteArray("{\"schemaVersion\":\"1\"}")}) {
            QVERIFY(Write(ProfileConfig::FileName(Temp.path()), Data)); Repository Settings(Temp.path());
            JsonStore Workspace(Settings.FileName(), {{"schemaVersion", 1}}, nullptr, JsonStore::Scope::Standalone, ProfilePartition(true, Temp.path(), {}));
            QVERIFY(!Settings.Writable()); QVERIFY(!Settings.Commit()); QCOMPARE(Bytes(Settings.FileName()),Data);
            QVERIFY(!Workspace.Writable()); QVERIFY(!Workspace.Replace(QJsonObject{{"schemaVersion",1},{"workspace",QJsonObject{}}}));
            QCOMPARE(Bytes(Settings.FileName()),Data);
            QVERIFY(Settings.Plugins("wlx").isEmpty());
        }
        // A legacy file that cannot be migrated blocks both stores, so the original is never shadowed.
        for (const auto& Data : {QByteArray("{broken"),QByteArray("{\"schemaVersion\":2}")}) {
            QTemporaryDir Legacy; QVERIFY(Write(Legacy.filePath("settings.json"), Data));
            Repository Settings(Legacy.path());
            JsonStore Workspace(Settings.FileName(), {{"schemaVersion", 1}}, nullptr, JsonStore::Scope::Standalone, ProfilePartition(true, Legacy.path(), {}));
            QVERIFY(!Settings.Writable()); QVERIFY(Settings.Error().contains("legacy-")); QVERIFY(!Settings.Commit());
            QVERIFY(!Workspace.Writable()); QVERIFY(!Workspace.Commit());
            QVERIFY(!QFileInfo::exists(Settings.FileName())); QCOMPARE(Bytes(Legacy.filePath("settings.json")), Data);
        }
    }
    void competingWritersAndReload()
    {
        QTemporaryDir Temp; Repository First(Temp.path()), Second(Temp.path());
        QVERIFY(First.Put(Section::Shortcuts,QJsonObject{{"F8","cm_Copy"}}));
        const auto Original = Bytes(First.FileName());
        QVERIFY(!Second.Put(Section::Shortcuts,QJsonObject{{"F7","cm_Copy"}}));
        QVERIFY(Second.Error().contains("changed-on-disk")); QCOMPARE(Bytes(First.FileName()),Original);
        QVERIFY(Second.Read(Section::Shortcuts).toObject().contains("F7"));
        QVERIFY(Second.Reload()); QCOMPARE(Second.Object(),First.Object());
        QVERIFY(Second.Put(Section::Shortcuts,QJsonObject{{"F6","cm_Copy"}}));
        QVERIFY(!First.Commit());
    }
    void lockedAndUnwritableKeepOriginal()
    {
        QTemporaryDir Temp; Repository Settings(Temp.path()); QVERIFY(Settings.Commit());
        const auto Original = Bytes(Settings.FileName());
        { QLockFile Lock(Settings.FileName()+".lock"); QVERIFY(Lock.tryLock());
          QVERIFY(!Settings.Put(Section::Shortcuts,QJsonObject{{"F8","cm_Copy"}})); QCOMPARE(Bytes(Settings.FileName()),Original); }
        QVERIFY(Settings.Commit());
        const auto Blocker = Temp.filePath("file-not-directory"); QVERIFY(Write(Blocker,"blocker"));
        Repository Blocked(Blocker); QVERIFY(!Blocked.Commit()); QCOMPARE(Bytes(Blocker),QByteArray("blocker"));
    }
    void workspaceSharesFileAndUnknownKeysRetained()
    {
        QTemporaryDir Temp; Repository Settings(Temp.path());
        JsonStore Workspace(Settings.FileName(), {{"schemaVersion", 1}}, nullptr, JsonStore::Scope::Standalone, ProfilePartition(true, Temp.path(), {}));
        QCOMPARE(QFileInfo(Settings.FileName()).fileName(), QString("HyperCommander.json"));
        auto Root = Settings.Object(); Root["futureExtension"] = QJsonObject{{"key",42}}; QVERIFY(Settings.Replace(Root));
        // Each store saves only its own keys; the other store's earlier save is not a conflict.
        const QJsonObject Geometry{{"geometry","AAAA"}};
        QVERIFY2(Workspace.Replace(QJsonObject{{"schemaVersion",1},{"workspace",Geometry}}), qPrintable(Workspace.Error()));
        QVERIFY2(Settings.Put(Section::Shortcuts,QJsonObject{{"F8","cm_Copy"}}), qPrintable(Settings.Error()));
        QVERIFY(!Settings.Object().contains("workspace")); QCOMPARE(Workspace.Object().keys(), QStringList({"schemaVersion","workspace"}));
        const auto Disk = QJsonDocument::fromJson(Bytes(Settings.FileName())).object();
        QCOMPARE(Disk["workspace"].toObject(), Geometry); QCOMPARE(Disk["shortcuts"].toObject()["F8"].toString(), QString("cm_Copy"));
        // A settings Replace carrying "workspace" never overwrites the workspace store's key.
        Root = Settings.Object(); Root["workspace"] = QJsonObject{{"geometry","BBBB"}}; Settings.Replace(Root);
        QCOMPARE(QJsonDocument::fromJson(Bytes(Settings.FileName())).object()["workspace"].toObject(), Geometry);
        Repository Reload(Temp.path()); QCOMPARE(Reload.Object()["futureExtension"].toObject()["key"].toInt(),42);
        QVERIFY(!Reload.Object().contains("workspace"));
        // Concurrent workspace writers still conflict on their own key.
        JsonStore Other(Settings.FileName(), {{"schemaVersion", 1}}, nullptr, JsonStore::Scope::Standalone, ProfilePartition(true, Temp.path(), {}));
        QVERIFY(Other.Replace(QJsonObject{{"schemaVersion",1},{"workspace",QJsonObject{{"geometry","CCCC"}}}}));
        QVERIFY(!Workspace.Replace(QJsonObject{{"schemaVersion",1},{"workspace",QJsonObject{{"geometry","DDDD"}}}}));
        QVERIFY(Workspace.Error().contains("changed-on-disk"));
        QVERIFY(Settings.Put(Section::Shortcuts,QJsonObject{{"F7","cm_Copy"}}));
    }
    void legacyProfileMigrates()
    {
        QTemporaryDir Temp;
        const QByteArray Legacy("{\"schemaVersion\":1,\"general\":{\"sizeInHeader\":\"kbytes\"},\"futureExtension\":7}");
        const QByteArray LegacyWorkspace("{\"schemaVersion\":1,\"workspace\":{\"version\":2,\"id\":\"legacy\"}}");
        QVERIFY(Write(Temp.filePath("settings.json"), Legacy)); QVERIFY(Write(Temp.filePath("workspace.json"), LegacyWorkspace));
        Repository Settings(Temp.path());
        JsonStore Workspace(Settings.FileName(), {{"schemaVersion", 1}}, nullptr, JsonStore::Scope::Standalone, ProfilePartition(true, Temp.path(), {}));
        QVERIFY(Settings.Writable()); QCOMPARE(Settings.SizeStyle(true), SizeFormats().indexOf("kbytes"));
        QCOMPARE(Settings.Read(Section::General).toObject()["shortcutPreset"].toString(), QString(hc::defaults::ExistingShortcutPreset));
        QCOMPARE(Settings.Object()["futureExtension"].toInt(), 7);
        QCOMPARE(Workspace.Object()["workspace"].toObject()["id"].toString(), QString("legacy"));
        const auto Disk = QJsonDocument::fromJson(Bytes(Settings.FileName())).object();
        QCOMPARE(Disk["schemaVersion"].toInt(), 1); QCOMPARE(Disk["general"].toObject()["sizeInHeader"].toString(), QString("kbytes"));
        QCOMPARE(Disk["workspace"].toObject()["version"].toInt(), 2);
        QCOMPARE(Bytes(Temp.filePath("settings.json")), Legacy); QCOMPARE(Bytes(Temp.filePath("workspace.json")), LegacyWorkspace);
        // Once HyperCommander.json exists, later legacy edits are ignored.
        QVERIFY(Write(Temp.filePath("settings.json"), "{\"schemaVersion\":1,\"general\":{\"sizeInHeader\":\"bytes\"}}"));
        Repository Again(Temp.path()); QCOMPARE(Again.SizeStyle(true), SizeFormats().indexOf("kbytes"));
    }
    void legacyProfileFromPreviousLocation()
    {
        QTemporaryDir Executable, User, Adjacent;
        const QByteArray UserSettings("{\"schemaVersion\":1,\"general\":{\"sizeInHeader\":\"kbytes\"}}");
        QVERIFY(Write(User.filePath("workspace.json"), "{\"schemaVersion\":1,\"workspace\":{\"id\":\"user\"}}"));
        QVERIFY(Write(User.filePath("settings.json"), UserSettings));
        QVERIFY(Write(Adjacent.filePath("settings.json"), "{\"schemaVersion\":1,\"general\":{\"sizeInHeader\":\"adaptive0\"}}"));
        // The first directory holding legacy files wins, and settings/workspace are not mixed across directories.
        Repository Settings(Executable.path(), {User.path(), Adjacent.path()});
        JsonStore Workspace(Settings.FileName(), {{"schemaVersion", 1}}, nullptr, JsonStore::Scope::Standalone,
            ProfilePartition(true, Executable.path(), {User.path(), Adjacent.path()}));
        QCOMPARE(QFileInfo(Settings.FileName()).absolutePath(), QFileInfo(Executable.path()).absoluteFilePath());
        QCOMPARE(Settings.SizeStyle(true), SizeFormats().indexOf("kbytes"));
        QCOMPARE(Workspace.Object()["workspace"].toObject()["id"].toString(), QString("user"));
        QCOMPARE(Bytes(User.filePath("settings.json")), UserSettings);
        QVERIFY(!QFileInfo::exists(ProfileConfig::FileName(User.path())));
        // Legacy files beside the target take precedence over previous default locations.
        QTemporaryDir Local; QVERIFY(Write(Local.filePath("settings.json"), "{\"schemaVersion\":1,\"general\":{\"sizeInHeader\":\"adaptive1\"}}"));
        Repository Near(Local.path(), {User.path()}); QCOMPARE(Near.SizeStyle(true), SizeFormats().indexOf("adaptive1"));
        JsonStore NearWorkspace(Near.FileName(), {{"schemaVersion", 1}}, nullptr, JsonStore::Scope::Standalone, ProfilePartition(true, Local.path(), {User.path()}));
        QVERIFY(!NearWorkspace.Object().contains("workspace"));
    }
    void workspaceOnlyProfileIsFreshInstall()
    {
        QTemporaryDir Temp;
        QVERIFY(Write(ProfileConfig::FileName(Temp.path()), "{\"schemaVersion\":1,\"workspace\":{\"id\":\"w\"}}"));
        Repository Settings(Temp.path()); QVERIFY(Settings.Writable());
        QCOMPARE(Settings.Read(Section::General).toObject()["shortcutPreset"].toString(), QString(hc::defaults::FreshShortcutPreset));
        QVERIFY(Settings.Commit());
        QCOMPARE(QJsonDocument::fromJson(Bytes(Settings.FileName())).object()["workspace"].toObject()["id"].toString(), QString("w"));
        Repository Restart(Temp.path());
        QCOMPARE(Restart.Read(Section::General).toObject()["shortcutPreset"].toString(), QString(hc::defaults::FreshShortcutPreset));
    }
    void partialTypesUseDefaultsWithoutWriting()
    {
        QTemporaryDir Temp; const QByteArray Data("{\"schemaVersion\":1,\"general\":{\"useBuiltInShortcuts\":\"false\"},\"plugins\":\"invalid\"}");
        QVERIFY(Write(ProfileConfig::FileName(Temp.path()),Data)); Repository Settings(Temp.path());
        QVERIFY(Settings.Writable()); QVERIFY(!Settings.Issues().isEmpty());
        QVERIFY(Settings.Read(Section::General).toObject()["useBuiltInShortcuts"].toBool());
        QVERIFY(Settings.Plugins("wlx").isEmpty()); QCOMPARE(Bytes(Settings.FileName()),Data);
    }
};
QTEST_GUILESS_MAIN(SettingsTests)
#include "tstSettings.moc"
