#pragma once
#include "UniqueLibs/remote/profiles/profiles.hpp"
#include "UniqueLibs/meta/tagSettings.hpp"
#include <QCoreApplication>
#include "UniqueLibs/ProductContants.hpp"
#include "../../commonLibs/Qt/sha256.hpp"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStringList>
#include <functional>
#include "UniqueLibs/document/documentHandlerSettings.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "profileConfig.hpp"
#include "unifiedConfig.hpp"
#include "updateSettings.hpp"

namespace hc::settings {
struct ConfigPaths {
    QString directory_, error_;
    // 이전 기본 위치. 설정 파일이 없을 때 이행 원본으로만 사용한다.
    QStringList legacy_;
    static ConfigPaths Resolve(const QStringList& Arguments, const QString& ExecutableDirectory,
        const QString& UserDirectory = hc::defaults::UserConfigDirectory(), bool Document = false)
    {
        QString Explicit; bool Portable = false, Seen = false;
        for (int Index = 1; Index < Arguments.size(); ++Index) {
            const auto& Arg = Arguments[Index];
            if (Arg == "--") break;
            if (Arg == "--portable") Portable = true;
            else if (Arg == "--config-dir" || Arg.startsWith("--config-dir=")) {
                if (Seen) return {{}, "duplicate-config-dir"};
                Seen = true;
                if (Arg == "--config-dir") {
                    if (++Index >= Arguments.size() || Arguments[Index].startsWith("--")) return {{}, "missing-config-dir"};
                    Explicit = Arguments[Index];
                } else Explicit = Arg.mid(13);
                if (Explicit.trimmed().isEmpty()) return {{}, "empty-config-dir"};
            }
        }
        // --config-dir가 없으면 실행 파일 폴더를 사용한다. --portable은 호환을 위해서만 받는다.
        const auto Path = Seen ? Explicit : Document ? hc::defaults::edit::ConfigDirectory(ExecutableDirectory) : hc::defaults::ConfigDirectory(ExecutableDirectory);
        if (Path.isEmpty()) return {{}, "unavailable-config-dir"};
        QStringList Legacy;
        if (!Seen && !Document) {
            const auto Adjacent = hc::defaults::LegacyConfigDirectory(ExecutableDirectory);
            for (const auto& Candidate : Portable ? QStringList{Adjacent, UserDirectory} : QStringList{UserDirectory, Adjacent})
                if (!Candidate.isEmpty()) Legacy.append(QDir::cleanPath(QFileInfo(Candidate).absoluteFilePath()));
        }
        return {QDir::cleanPath(QFileInfo(Path).absoluteFilePath()), {}, Legacy};
    }
};

enum class Section { General, Appearance, Shortcuts, Favorites, FileSets, Editors, Plugins, Columns, Automation, Options, Connections, TabGroups, Books };
inline QString SectionName(Section Value)
{
    switch (Value) {
    case Section::General: return "general";
    case Section::Appearance: return "appearance";
    case Section::Shortcuts: return "shortcuts";
    case Section::Favorites: return "favorites";
    case Section::FileSets: return "fileSets";
    case Section::Editors: return "editors";
    case Section::Plugins: return "plugins";
    case Section::Columns: return "columns";
    case Section::Automation: return "automation";
    case Section::Options: return "options";
    case Section::Connections: return "connections";
    case Section::TabGroups: return "tabGroups";
    case Section::Books: return "books";
    }
    return {};
}
inline QStringList SizeFormats()
{
    return {"bytes", "kbytes", "adaptive3", "adaptive2", "adaptive1", "adaptive0",
        "adaptiveT3", "adaptiveT2", "adaptiveT1", "adaptiveT0", "adaptiveM1", "adaptiveM0"};
}
// 이전 API는 유지하고 제품 정의는 한 헤더에서만 만든다.
inline QJsonObject Defaults() { return hc::defaults::Settings(true); }
inline QJsonObject MergeDefaults(QJsonObject Value, const QJsonObject& Base, const QString& Path, QStringList& Issues)
{
    for (auto It = Base.begin(); It != Base.end(); ++It) {
        const auto Key = Path.isEmpty() ? It.key() : Path + '.' + It.key();
        if (!Value.contains(It.key())) Value[It.key()] = It.value();
        else if (Value.value(It.key()).type() != It.value().type()) {
            Issues.append(Key); Value[It.key()] = It.value();
        } else if (It.value().isObject()) {
            const auto Child = Value.value(It.key()).toObject(), ChildBase = It.value().toObject();
            // 사용자가 지운 구형 그룹 색상과 아직 지원하지 않는 버전의 문서는 보존한다.
            if (Key == "fileSets" || Key.endsWith(".fileSets") || (Child.contains("version") && ChildBase.contains("version") && Child["version"] != ChildBase["version"])) continue;
            Value[It.key()] = MergeDefaults(Child, ChildBase, Key, Issues);
        }
    }
    return Value;
}

class JsonStore : public QObject {
public:
    enum class Scope { Standalone, Product, Workspace };
    // Stores sharing one file own disjoint top-level keys. Each compares and replaces only its own keys.
    struct Partition {
        QStringList keys_;
        bool only_ = false;                          // true: keys_만 소유, false: keys_를 제외한 키를 소유
        std::function<bool(QString&)> prepare_;     // 읽기 전에 한 번 실행한다(이전 파일 이행 등).
        bool Shared() const { return !keys_.isEmpty(); }
        bool Owns(const QString& Key) const { return Key == "schemaVersion" || keys_.contains(Key) == only_; }
    };
    explicit JsonStore(QString FileName, QJsonObject Defaults = hc::defaults::StoreDefaults(), QObject* Parent = nullptr, Scope Domain = Scope::Standalone,
        Partition Part = {})
        : QObject(Parent), path_(QFileInfo(FileName).absoluteFilePath()), defaults_(std::move(Defaults)), scope_(Domain), partition_(std::move(Part)) { Reload(); }
    const QString& FileName() const { return path_; }
    const QString& Error() const { return error_; }
    const QStringList& Issues() const { return issues_; }
    bool Writable() const { return writable_; }
    bool Exists() const { return exists_; }
    QJsonObject Object() const { return document_; }
    QJsonObject CommittedObject() const { return committedDocument_; }
    bool Editing() const { return editing_; }
    void SetErrorHandler(std::function<void(const QString&)> Handler) { errorHandler_ = std::move(Handler); }
    bool Reload()
    {
        editing_ = false; error_.clear(); issues_.clear(); writable_ = true; document_ = defaults_; committedDocument_ = defaults_;
        if (!read(original_, exists_)) { writable_ = false; return fail(readError_.isEmpty() ? "read-failed" : readError_); }
        if (!exists_) return true;
        QJsonParseError Parse;
        const auto Doc = QJsonDocument::fromJson(original_, &Parse);
        if (Parse.error != QJsonParseError::NoError || !Doc.isObject()) { writable_ = false; return fail("invalid-json"); }
        if (Doc.object().value("schemaVersion") != defaults_.value("schemaVersion")) { writable_ = false; return fail("unsupported-schema-version"); }
        auto Loaded = Doc.object(); migrate(Loaded);
        document_ = MergeDefaults(Loaded, defaults_, {}, issues_);
        normalize(document_, issues_);
        committedDocument_ = document_;
        return true;
    }
    void BeginEdit() { editing_ = true; }
    void DiscardEdit() { Reload(); }
    bool Replace(const QJsonObject& Value)
    {
        if (!writable_) return fail("read-only");
        document_ = Value;
        return editing_ || Commit();
    }
    bool Commit()
    {
        if (!writable_) return fail("read-only");
        if (document_.value("schemaVersion") != defaults_.value("schemaVersion")) return fail("invalid-schema-version");
        QStringList Problems;
        auto Validated = MergeDefaults(document_, defaults_, {}, Problems);
        if (!Problems.isEmpty()) return fail("invalid-fields: " + Problems.join(", "));
        normalize(Validated, Problems);
        if (!Problems.isEmpty() || Validated != document_) return fail("invalid-fields");
        if (scope_ != Scope::Standalone) {
            auto Base = QJsonDocument::fromJson(original_).object(); Base["schemaVersion"] = 2;
            auto Desired = exists_ ? UnifiedConfig::Changed(committedDocument_, document_, Base) : document_;
            Desired["schemaVersion"] = 2;
            QJsonObject Saved; QString Error;
            if (!UnifiedConfig::Save(path_, Base, Desired, Saved, Error)) return fail(Error);
            document_ = MergeDefaults(project(Saved), defaults_, {}, issues_);
            committedDocument_ = document_; original_ = QJsonDocument(project(Saved)).toJson();
            exists_ = true; error_.clear(); return true;
        }
        if (!QDir().mkpath(QFileInfo(path_).absolutePath())) return fail("create-directory-failed");
        QLockFile Lock(path_ + ".lock"); Lock.setStaleLockTime(0);
        if (!Lock.tryLock(SaveWaitMs)) return fail("file-locked");
        QByteArray Current; bool Exists = false;
        if (!readFile(Current, Exists)) return fail("read-before-save-failed");
        auto Output = document_;
        if (partition_.Shared()) {
            // Keys owned by other stores keep their disk values; only changes to our keys conflict.
            QJsonObject Disk;
            if (Exists) {
                const auto Doc = QJsonDocument::fromJson(Current);
                if (!Doc.isObject() || Doc.object().value("schemaVersion") != defaults_.value("schemaVersion")) return fail("changed-on-disk");
                Disk = Doc.object();
            }
            const auto Mine = [this](const QJsonObject& Root) { auto Result = owned(Root); Result.remove("schemaVersion"); return Result; };
            if (Mine(Disk) != Mine(QJsonDocument::fromJson(original_).object())) return fail("changed-on-disk");
            for (const auto& Key : Disk.keys()) if (partition_.Owns(Key)) Disk.remove(Key);
            for (auto It = document_.begin(); It != document_.end(); ++It) if (partition_.Owns(It.key())) Disk[It.key()] = It.value();
            Output = Disk;
        }
        // Compare the bytes, including whitespace, under the same lock used by every writer.
        else if (Exists != exists_ || hc::crypto::Sha256::Hash(Current)
            != hc::crypto::Sha256::Hash(original_)) return fail("changed-on-disk");
        auto Bytes = QJsonDocument(Output).toJson(QJsonDocument::Indented);
        Bytes.replace("\n", "\r\n");
        if (Bytes.size() > maxBytes_) return fail("document-too-large");
        if (!WriteAtomically(path_, Bytes)) return fail("atomic-save-failed");
        committedDocument_ = document_; exists_ = true; error_.clear(); issues_.clear();
        original_ = partition_.Shared() ? QJsonDocument(owned(Output)).toJson(QJsonDocument::Compact) : Bytes;
        return true;
    }
protected:
    virtual void migrate(QJsonObject&) {}
    virtual void normalize(QJsonObject&, QStringList&) {}
    const QJsonObject& defaultDocument() const { return defaults_; }
private:
    bool read(QByteArray& Bytes, bool& Exists) const
    {
        readError_.clear();
        if (scope_ != Scope::Standalone) {
            QJsonObject Root; QString Error;
            if (!UnifiedConfig::Load(path_, Root, Error)) { readError_ = Error; return false; }
            Exists = QFileInfo::exists(path_); Bytes = QJsonDocument(project(Root)).toJson(); return true;
        }
        if (partition_.prepare_ && !partition_.prepare_(readError_)) return false;
        if (!readFile(Bytes, Exists)) return false;
        if (!partition_.Shared() || !Exists) return true;
        // 손상된 문서는 그대로 넘겨 Reload가 오류를 보고하게 한다.
        const auto Doc = QJsonDocument::fromJson(Bytes);
        if (Doc.isObject()) Bytes = QJsonDocument(owned(Doc.object())).toJson(QJsonDocument::Compact);
        return true;
    }
    bool readFile(QByteArray& Bytes, bool& Exists) const
    {
        QFile File(path_); Exists = QFileInfo::exists(path_);
        if (!Exists) { Bytes.clear(); return true; }
        if (!File.open(QIODevice::ReadOnly) || File.size() > maxBytes_) return false;
        Bytes = File.read(maxBytes_ + 1); return File.error() == QFileDevice::NoError && Bytes.size() <= maxBytes_;
    }
    QJsonObject project(QJsonObject Root) const
    {
        if (scope_ == Scope::Workspace) {
            QJsonObject Result{{"schemaVersion", 1}};
            if (Root.contains("workspace")) Result["workspace"] = Root["workspace"];
            return Result;
        }
        return Root;
    }
    QJsonObject owned(const QJsonObject& Root) const
    {
        QJsonObject Result;
        for (auto It = Root.begin(); It != Root.end(); ++It) if (partition_.Owns(It.key())) Result[It.key()] = It.value();
        return Result;
    }
    bool fail(const QString& Code)
    {
        error_ = path_ + ": " + Code;
        if (errorHandler_) errorHandler_(error_);
        return false;
    }
    static constexpr qint64 maxBytes_ = 16 * 1024 * 1024;
    QString path_, error_;
    mutable QString readError_;
    QJsonObject defaults_, document_, committedDocument_;
    QByteArray original_;
    QStringList issues_;
    bool exists_ = false, writable_ = true, editing_ = false;
    std::function<void(const QString&)> errorHandler_;
    Scope scope_;
    Partition partition_;
};

// In HyperCommander.json the settings store owns every key except "workspace"; the workspace store owns only "workspace".
inline JsonStore::Partition ProfilePartition(bool Workspace, const QString& Directory, const QStringList& Legacy)
{
    return {{"workspace"}, Workspace, [Directory, Legacy](QString& Error) { return ProfileConfig::Migrate(Directory, Legacy, Error); }};
}

class Repository : public JsonStore {
public:
    static QJsonObject DefaultsForDirectory(const QString& Directory, const QStringList& Legacy = {})
    {
        // 신규 설치는 제품 기본값, 기존 설치(이행할 이전 설정 포함)의 누락 키는 호환 프리셋을 사용한다.
        return hc::defaults::Settings(ProfileConfig::HasSettings(Directory, Legacy));
    }
    explicit Repository(const QString& Directory, const QStringList& Legacy = {})
        : JsonStore(ProfileConfig::FileName(Directory), DefaultsForDirectory(Directory, Legacy), nullptr, Scope::Standalone,
            ProfilePartition(false, Directory, Legacy)) { Reload(); }
    QJsonValue Read(Section Domain) const { return Object().value(SectionName(Domain)); }
    bool Put(Section Domain, const QJsonValue& Value)
    {
        auto Next = Object(); Next[SectionName(Domain)] = Value;
        if (Domain == Section::Editors) {
            auto Editors = Value.isArray() ? Read(Domain).toObject() : Value.toObject();
            if (Value.isArray()) Editors["items"] = Value;
            Next[SectionName(Domain)] = hc::document::MigrateEditors(Editors);
        }
        if (Domain == Section::Appearance && Value.isObject()) {
            auto Appearance = Value.toObject();
            migrateFonts(Appearance);
            Next["appearance"] = Appearance;
        }
        if (Next[SectionName(Domain)].isObject()) {
            // 일부 필드만 저장하는 기존 호출자도 누락된 제품 기본값을 함께 보존한다.
            // 잘못된 타입은 초안에 남겨 Commit의 검증에서 거부한다.
            QStringList Problems;
            const auto Merged = MergeDefaults(Next[SectionName(Domain)].toObject(),
                defaultDocument()[SectionName(Domain)].toObject(), SectionName(Domain), Problems);
            if (Problems.isEmpty()) {
                Next[SectionName(Domain)] = Merged;
                if (Domain == Section::Appearance) {
                    auto Appearance = Merged;
                    Appearance["fonts"] = hc::defaults::EffectiveFonts(Merged["fonts"].toObject());
                    Next["appearance"] = Appearance;
                }
            }
        }
        if (Domain == Section::Connections && !hc::remote::profiles::Valid(Next["connections"].toObject())) return false;
        hc::defaults::MigrateCommandSettings( Next );
        return Replace(Next);
    }
    QJsonArray Plugins(const QString& Format) const { return Read(Section::Plugins).toObject().value(Format).toArray(); }
    bool SetPlugins(const QString& Format, const QJsonArray& Items)
    { auto Next = Read(Section::Plugins).toObject(); Next[Format] = Items; return Put(Section::Plugins, Next); }
    int SizeStyle(bool Header) const
    { return qMax(0, SizeFormats().indexOf(Read(Section::General).toObject().value(Header ? "sizeInHeader" : "sizeInFooter").toString())); }
protected:
    static void migrateFonts(QJsonObject& Appearance)
    {
        // 기본값으로 누락 키가 채워지기 전에 구버전의 pt만 있는 레코드를 판별한다.
        auto Fonts = Appearance.value("fonts").toObject();
        for (const auto* Role : {"menu", "dialog", "list"}) {
            auto Font = Fonts.value(Role).toObject();
            if (!Font.contains("pointSize") && !Font.contains("pixelSize")) continue;
            hc::defaults::SetFontSize(Font, hc::defaults::ReadFontPx(Font, Role));
            Fonts[Role] = Font;
        }
        auto Menu = Fonts.value("menu").toObject();
        if (!Menu.isEmpty() && !Menu.contains("mode")) {
            const auto Dialog = Fonts.value("dialog").toObject();
            const auto Default = hc::defaults::FontDefaults("dialog");
            const auto Family = Default["family"].toString();
            const int Px = Menu["pixelSize"].toInt(Default["pixelSize"].toInt());
            const int Delta = Px - Dialog["pixelSize"].toInt(Default["pixelSize"].toInt());
            const bool Follow = Px && Menu["family"].toString(Family) == Dialog["family"].toString(Family)
                && Delta >= -4 && Delta <= 4;
            Menu["mode"] = Follow ? "screen" : "custom";
            Menu["offset"] = Follow ? Delta : 0;
            Fonts["menu"] = Menu;
        }
        if (!Fonts.isEmpty()) Appearance["fonts"] = Fonts;
    }
    void migrate(QJsonObject& Document) override
    {
        Document["editors"] = hc::document::MigrateEditors(Document["editors"]);
        hc::defaults::MigrateCommandSettings( Document );
        auto Appearance = Document["appearance"].toObject();
        const auto Selected = Appearance.value("schemes").toObject().value(Appearance.value("selected").toString()).toObject();
        // These preferences moved to the shared display settings. Keep the source for file rule imports.
        for (const auto* Key : {"fonts", "inverseCursor", "inverseSelection"})
            if (!Appearance.contains(Key) && Selected.contains(Key)) Appearance[Key] = Selected[Key];
        migrateFonts(Appearance);
        Document["appearance"] = Appearance;

        auto General = Document["general"].toObject();
        const auto Mode = General.value("themeMode");
        if ((Mode.isString() && Mode.toString().isEmpty()) || (Mode.isUndefined() && !Selected.isEmpty()))
            General["themeMode"] = Selected["dark"].toBool() ? "dark" : "light";
        const auto Audio = General.value("audioPreview");
        if (Audio.isObject()) General["audioPreview"] = hc::defaults::MigrateAudioPreview(Audio.toObject());
        // 탭 두 번 누르기는 단독 모드 설정에서 탭 설정으로 옮겼다. 꺼 둔 값을 이어받는다.
        if (!General.contains("tabs") && General.value("solo").toObject().value("tabDoubleClick") == QJsonValue(false))
            General["tabs"] = QJsonObject{{"doubleClick", "none"}};
        if (!General.isEmpty()) Document["general"] = General;
    }
    // MergeDefaults가 빠진 값과 형식을 처리한다. 여기서는 범위를 벗어난 필드만 복구한다.
    static QJsonObject normalizeVideo(QJsonObject Video, QStringList& Issues)
    {
        const auto Defaults = hc::defaults::VideoPlayer();
        const auto Validate = [&](QJsonObject& Values, const QJsonObject& Base, const QString& Prefix) {
            const auto Check = [&](const QString& Key, bool Valid) {
                if (Valid) return;
                Values[Key] = Base.value(Key);
                Issues.append(Prefix + Key);
            };
            const auto Range = [&](const QString& Key, int Low, int High) {
                const int Number = Values.value(Key).toInt(-1);
                Check(Key, Number >= Low && Number <= High);
            };
            const auto Choice = [&](const QString& Key, const QStringList& Choices) {
                Check(Key, Choices.contains(Values.value(Key).toString()));
            };
            if (Prefix == "general.videoPlayer.") {
                Choice("quickAction", {"still", "mutedPlay", "play"});
                Choice("viewerStart", {"play", "still"});
                Choice("atEnd", {"stop", "repeat", "next"});
                Choice("hardwareDecoding", {"auto", "off"});
                Choice("pipOnExit", {"close", "keep"});
                Choice("pipSize", {"small", "normal", "large"});
                Choice("pipCorner", {"topLeft", "topRight", "bottomLeft", "bottomRight"});
                Range("volume", 0, 200);
                Range("posterPercent", 0, 100);
                Range("stepSeconds", 1, 60);
                Range("materializeLimitMiB", 16, 8192);
                Check("audioDevice", Values.value("audioDevice").toString().size() <= 1024);
                Check("extensions", Values.value("extensions").toString().size() <= 1024);
                for (const auto* Key : {"subtitleLanguages", "audioLanguage"})
                    Check(Key, Values.value(Key).toString().size() <= 128);
            } else {
                Range("size", 50, 200);
                Range("bottom", 0, 40);
                Range("outline", 0, 4);
                const auto Font = Values.value("font").toString().trimmed();
                Check("font", !Font.isEmpty() && Font.size() <= 128);
                Choice("encoding", {"auto", "UTF-8", "CP949", "Shift_JIS", "GB18030", "UTF-16LE", "UTF-16BE"});
                static const QRegularExpression Color("^#[0-9A-Fa-f]{6}$"), Background("^#[0-9A-Fa-f]{8}$");
                Check("color", Color.match(Values.value("color").toString()).hasMatch());
                Check("background", Background.match(Values.value("background").toString()).hasMatch());
            }
        };
        Validate(Video, Defaults, "general.videoPlayer.");
        auto Subtitle = Video.value("subtitle").toObject();
        Validate(Subtitle, Defaults.value("subtitle").toObject(), "general.videoPlayer.subtitle.");
        Video["subtitle"] = Subtitle;
        return Video;
    }
    void normalize(QJsonObject& Document, QStringList& Issues) override
    {
        const auto Report = [&](const QString& Path) { if (!Issues.contains(Path)) Issues.append(Path); };
        auto General = Document["general"].toObject();
        General["tags"] = hc::meta::NormalizeTagSettings(General["tags"].toObject(), Issues);
        if (!hc::defaults::ShortcutPresetIds().contains(General["shortcutPreset"].toString())) { General["shortcutPreset"] = hc::defaults::DefaultValue("general/shortcutPreset"); Report("general.shortcutPreset"); }
        for (const auto* Key : {"sizeInHeader", "sizeInFooter"})
            if (!SizeFormats().contains(General[Key].toString())) { General[Key] = hc::defaults::DefaultValue("general/" + QString(Key)); Report(QString("general.") + Key); }
        if (!QStringList{"all", "associated", "standard", "none"}.contains(General["iconMode"].toString())) { General["iconMode"] = hc::defaults::DefaultValue("general/iconMode"); Report("general.iconMode"); }
        for (const auto* Key : {"specialFolderIcons", "virtualFolderIcons", "explorerDefaultIcons", "iconOverlays"})
            if (General.contains(Key) && !General[Key].isBool()) { General[Key] = hc::defaults::DefaultValue("general/" + QString(Key)); Report(QString("general.") + Key); }
        if (!QStringList{"plain", "brackets", "suffix"}.contains(General["directoryStyle"].toString())) { General["directoryStyle"] = hc::defaults::DefaultValue("general/directoryStyle"); Report("general.directoryStyle"); }
        if (General.contains("singleInstance") && !General["singleInstance"].isBool()) { General["singleInstance"] = hc::defaults::DefaultValue("general/singleInstance"); Report("general.singleInstance"); }
        if (General.contains("closeToTray") && !General["closeToTray"].isBool()) { General["closeToTray"] = hc::defaults::DefaultValue("general/closeToTray"); Report("general.closeToTray"); }
        if (General.contains("startHyperSearch") && !General["startHyperSearch"].isBool()) { General["startHyperSearch"] = hc::defaults::DefaultValue("general/startHyperSearch"); Report("general.startHyperSearch"); }
        if (General.contains("newTabPosition") && !QStringList{"last", "right", "left", "first"}.contains(General["newTabPosition"].toString())) { General["newTabPosition"] = hc::defaults::DefaultValue("general/newTabPosition"); Report("general.newTabPosition"); }
        auto Search = General["search"].toObject();
        const auto Defaults = hc::defaults::IndexSearch();
        const auto Repair = [&](const QString& Key) {
            Search[Key] = Defaults[Key];
            Report("general.search." + Key);
        };
        if (Search["syntax"] != "hc" && Search["syntax"] != "everything") Repair("syntax");
        if (Search["endMatch"] != "full" && Search["endMatch"] != "stem") Repair("endMatch");
        if (Search["pageSize"].toInt() < 1 || Search["pageSize"].toInt() > 1000) Repair("pageSize");
        for (const auto* Key : {"composing", "hideInaccessible"}) if (!Search[Key].isBool()) Repair(Key);
        General["search"] = Search;
        if (General.contains("refresh")) {
            auto Refresh = General["refresh"].toObject();
            const auto Seconds = Refresh["fallbackSeconds"].toDouble(-1);
            if (!Refresh["fallbackSeconds"].isDouble() || Seconds < 1 || Seconds > 86400 || Seconds != double(qint64(Seconds))) {
                Refresh["fallbackSeconds"] = hc::defaults::DefaultValue("general/refresh/fallbackSeconds"); Report("general.refresh.fallbackSeconds");
            }
            General["refresh"] = Refresh;
        }
        General["videoPlayer"] = normalizeVideo(General.value("videoPlayer").toObject(), Issues);
        if (General.contains("audioPreview")) {
            auto Audio = General["audioPreview"].toObject();
            const auto Whole = [&](const char* Key, int Low, int High) {
                const auto Value = Audio[Key].toDouble(-1);
                if (!Audio[Key].isDouble() || Value < Low || Value > High || Value != double(qint64(Value))) { Audio[Key] = hc::defaults::DefaultValue("general/audioPreview/" + QString(Key)); Report(QString("general.audioPreview.") + Key); }
            };
            Whole("volume", 0, 100); Whole("materializeLimitMiB", 16, 8192);
            for (const auto* Key : {"muted", "autoNext", "shuffle", "normalize", "normalizeNetwork"})
                if (!Audio[Key].isBool()) { Audio[Key] = hc::defaults::DefaultValue("general/audioPreview/" + QString(Key)); Report(QString("general.audioPreview.") + Key); }
            const auto RepairAudio = [&](const QString& Key) {
                Audio[Key] = hc::defaults::AudioPreview()[Key];
                Report("general.audioPreview." + Key);
            };
            if (!QStringList{"measure", "tagFirst", "tagOnly"}.contains(Audio["normalizeMethod"].toString())) RepairAudio("normalizeMethod");
            if (!QStringList{"auto", "track", "album"}.contains(Audio["normalizeScope"].toString())) RepairAudio("normalizeScope");
            if (!QJsonArray{-18, -16, -14}.contains(Audio["normalizeTarget"])) RepairAudio("normalizeTarget");
            // 나중에 더한 값이라 없으면 기본(켬)을 쓴다.
            if (Audio.contains("animateNowPlaying") && !Audio["animateNowPlaying"].isBool()) { Audio["animateNowPlaying"] = hc::defaults::DefaultValue("general/audioPreview/animateNowPlaying"); Report("general.audioPreview.animateNowPlaying"); }
            if (!QStringList{"off", "folder", "one"}.contains(Audio["repeat"].toString())) { Audio["repeat"] = hc::defaults::DefaultValue("general/audioPreview/repeat"); Report("general.audioPreview.repeat"); }
            if (!Audio["extensions"].isString() || Audio["extensions"].toString().size() > 1024) {
                Audio["extensions"] = hc::defaults::AudioPreview()["extensions"]; Report("general.audioPreview.extensions");
            }
            General["audioPreview"] = Audio;
        }
        if (General.contains("workspaces") && General["workspaces"].toObject().value("version").toInt(1) == 1) {
            const auto Before = General["workspaces"].toObject();
            hc::workspace::WriteSettings(General, hc::workspace::ReadSettings(General));
            const auto After = General["workspaces"].toObject();
            for (auto It = Before.begin(); It != Before.end(); ++It)
                if (It.value() != After.value(It.key())) Report("general.workspaces." + It.key());
        }
        if (General.contains("solo")) {
            auto Solo = General["solo"].toObject();
            const auto Base = hc::defaults::Solo();
            const auto RepairSolo = [&](const QString& Key) { Solo[Key] = Base[Key]; Report("general.solo." + Key); };
            // 값을 더한 뒤의 옛 설정에는 없을 수 있다. 없으면 기본값을 채우고 알리지 않는다.
            for (auto It = Base.begin(); It != Base.end(); ++It) if (!Solo.contains(It.key())) Solo[It.key()] = It.value();
            if (!Solo["rememberState"].isBool()) RepairSolo("rememberState");
            if (!QStringList{"wide", "same"}.contains(Solo["columns"].toString())) RepairSolo("columns");
            if (!QStringList{"full", "beside"}.contains(Solo["quickPlacement"].toString())) RepairSolo("quickPlacement");
            const auto Targets = Solo["autoOpen"].toArray();
            if (!Solo["autoOpen"].isArray() || std::ranges::any_of(Targets, [](const QJsonValue& Value) { return !hc::defaults::SoloAutoTargets().contains(Value.toString()); }))
                RepairSolo("autoOpen");
            General["solo"] = Solo;
        }
        if (General.contains("tabs")) {
            auto Tabs = General["tabs"].toObject();
            const auto Base = hc::defaults::Tabs();
            const auto RepairTabs = [&](const QString& Key) { Tabs[Key] = Base[Key]; Report("general.tabs." + Key); };
            for (auto It = Base.begin(); It != Base.end(); ++It) if (!Tabs.contains(It.key())) Tabs[It.key()] = It.value();
            const auto Choices = hc::defaults::TabChoices();
            for (auto It = Choices.cbegin(); It != Choices.cend(); ++It) if (!It->contains(Tabs[It.key()].toString())) RepairTabs(It.key());
            for (const auto* Key : {"openExisting", "switcher"}) if (!Tabs[Key].isBool()) RepairTabs(Key);
            const auto Count = Tabs["closedCount"].toDouble(-1);
            if (!Tabs["closedCount"].isDouble() || Count < 0 || Count > hc::defaults::MaxClosedTabs || Count != double(qint64(Count))) RepairTabs("closedCount");
            General["tabs"] = Tabs;
        }
        if (General.contains("git")) {
            auto Git = General["git"].toObject();
            const auto Base = hc::defaults::Git();
            const auto RepairGit = [&](const QString& Key) { Git[Key] = Base[Key]; Report("general.git." + Key); };
            for (auto It = Base.begin(); It != Base.end(); ++It) if (!Git.contains(It.key())) Git[It.key()] = It.value();
            for (const auto* Key : {"branchButton", "lastChange"}) if (!Git[Key].isBool()) RepairGit(Key);
            if (!Git["programPath"].isString()) RepairGit("programPath");
            for (const auto& [Key, Values] : std::initializer_list<std::pair<const char*, QStringList>>{{"program", {"auto", "path"}},
                     {"acquire", {"ask", "auto", "never"}}, {"networkDrives", {"click", "auto", "never"}}, {"openIn", {"opposite", "tab"}},
                     {"extractDate", {"last", "commit", "now"}}, {"extractContent", {"raw", "filtered"}}})
                if (!Values.contains(Git[Key].toString())) RepairGit(Key);
            General["git"] = Git;
        }
        if (General.contains("menuMigrations") && !General["menuMigrations"].isArray()) { General["menuMigrations"] = QJsonArray{}; Report("general.menuMigrations"); }
        auto Update = General.value("update").toObject();
        if (Update.contains("checkIntervalDays") && Update["checkIntervalDays"] != QJsonValue(UpdateCheckIntervalDays(Update))) {
            Update["checkIntervalDays"] = UpdateCheckIntervalDays(Update);
            General["update"] = Update; Report("general.update.checkIntervalDays");
        }
        Document["general"] = General;
        auto Copy = Document["options"].toObject();
        for (const auto* Key : {"folderSizeOnSpace", "folderSizeBeforeOperations", "folderSizeUseEverything"})
            if (Copy.contains(Key) && !Copy[Key].isBool()) { Copy[Key] = hc::defaults::DefaultValue("options/" + QString(Key)); Report(QString("options.") + Key); }
        if (Copy.contains("folderSizeMode") && !QStringList{"manual", "local", "all", "everything"}.contains(Copy["folderSizeMode"].toString())) {
            Copy["folderSizeMode"] = hc::defaults::DefaultValue("options/folderSizeMode"); Report("options.folderSizeMode");
        }
        for (const auto* Key : {"copyMetadata", "copyVerify", "copyAcl", "copyStreams", "saveJobProgress", "showJobDetails", "enableJobRecovery", "jobCloseOnSuccess", "delayedFileWrites", "serverSideCopy", "renameInDialog", "renameSelectExtension", "renameOnSlowClick", "audioOpenInternally"}) if (Copy.contains(Key) && !Copy[Key].isBool()) {
            Copy[Key] = hc::defaults::DefaultValue("options/" + QString(Key)); Report(QString("options.") + Key);
        }
        if (Copy.contains("copyPattern")) {
            const auto Pattern = Copy["copyPattern"].toString(); bool Valid = Copy["copyPattern"].isString() && !Pattern.trimmed().isEmpty() && Pattern.toUtf8().size() <= 4096;
            for (const auto Ch : Pattern) if (Ch.unicode() < 32 || QStringLiteral("/\\:").contains(Ch)) Valid = false;
            for (const auto& Part : Pattern.split(';')) if (Part.trimmed().isEmpty()) Valid = false;
            if (!Valid) { Copy["copyPattern"] = hc::defaults::DefaultValue("options/copyPattern"); Report("options.copyPattern"); }
        }
        if (Copy.contains("copySpeedMiB")) {
            const auto Speed = Copy["copySpeedMiB"].toDouble(-1);
            if (!Copy["copySpeedMiB"].isDouble() || Speed < 0 || Speed > 1048576 || Speed != double(qint64(Speed))) { Copy["copySpeedMiB"] = hc::defaults::DefaultValue("options/copySpeedMiB"); Report("options.copySpeedMiB"); }
        }
        if (Copy.contains("deleteToRecycle") && !Copy["deleteToRecycle"].isBool()) { Copy["deleteToRecycle"] = hc::defaults::DefaultValue("options/deleteToRecycle"); Report("options.deleteToRecycle"); }
        for (const auto* Key : {"recycleView", "recycleLocationMenu"}) if (Copy.contains(Key) && !Copy[Key].isBool()) {
            Copy[Key] = hc::defaults::DefaultValue(QStringLiteral("options/") + Key); Report(QStringLiteral("options.") + Key);
        }
        if (Copy.contains("recycleFavorite") && !QStringList{"all", "drive"}.contains(Copy["recycleFavorite"].toString())) {
            Copy["recycleFavorite"] = hc::defaults::DefaultValue("options/recycleFavorite"); Report("options.recycleFavorite");
        }
        if (Copy.contains("recycleConflict") && !QStringList{"ask", "keepBoth", "replace", "skip"}.contains(Copy["recycleConflict"].toString())) {
            Copy["recycleConflict"] = hc::defaults::DefaultValue("options/recycleConflict"); Report("options.recycleConflict");
        }
        if (Copy.contains("jobNotification") && !QStringList{"none", "status", "attention", "sound"}.contains(Copy["jobNotification"].toString())) { Copy["jobNotification"] = hc::defaults::DefaultValue("options/jobNotification"); Report("options.jobNotification"); }
        if (Copy.contains("jobGraphAxis") && !QStringList{"progress", "time"}.contains(Copy["jobGraphAxis"].toString())) {
            Copy["jobGraphAxis"] = hc::defaults::DefaultValue("options/jobGraphAxis"); Report("options.jobGraphAxis");
        }
        if (Copy.contains("queueInsertion") && !QStringList{"first", "last"}.contains(Copy["queueInsertion"].toString())) { Copy["queueInsertion"] = hc::defaults::DefaultValue("options/queueInsertion"); Report("options.queueInsertion"); }
        if (Copy.contains("jobManagerAutoSize") && !Copy["jobManagerAutoSize"].isBool()) {
            Copy["jobManagerAutoSize"] = hc::defaults::DefaultValue("options/jobManagerAutoSize"); Report("options.jobManagerAutoSize");
        }
        if (Copy.contains("jobConcurrency") && (!Copy["jobConcurrency"].isDouble()
            || Copy["jobConcurrency"].toDouble() < hc::product::jobConcurrencyMin
            || Copy["jobConcurrency"].toDouble() > hc::product::jobConcurrencyMax
            || Copy["jobConcurrency"].toDouble() != Copy["jobConcurrency"].toInt())) {
            Copy["jobConcurrency"] = hc::defaults::DefaultValue("options/jobConcurrency"); Report("options.jobConcurrency");
        }
        Document["options"] = Copy;
        auto Favorites = Document["favorites"].toObject();
        if (!QStringList{"none","top","bottom"}.contains(Favorites["drivesOn"].toString())) { Favorites["drivesOn"] = hc::defaults::DefaultValue("favorites/drivesOn"); Report("favorites.drivesOn"); }
        Document["favorites"] = Favorites;
        auto Plugins = Document["plugins"].toObject();
        if (!QStringList{"manual", "automatic", "force"}.contains(Plugins["viewerSelection"].toString())) { Plugins["viewerSelection"] = hc::defaults::DefaultValue("plugins/viewerSelection"); Report("plugins.viewerSelection"); }
        for (const auto* Format : {"wlx","wcx","wfx","wdx","dopusVfs","dopusViewer"}) {
            const auto Entries = Plugins[Format].toArray(); QJsonArray Valid;
            for (const auto& Entry : Entries) {
                auto Record = Entry.toObject();
                if (!Entry.isObject() || !Record["path"].isString() || Record["path"].toString().isEmpty() || Valid.size() >= 1000) { Report(QString("plugins.") + Format); continue; }
                // A malformed approval never becomes an in-process execution request.
                if (Record.contains("hostEnabled") && !Record["hostEnabled"].isBool()) { Record["hostEnabled"] = hc::defaults::DefaultValue("pluginRecord/invalidHostEnabled"); Record["hostReviewed"] = QJsonObject{}; Report(QString("plugins.") + Format + ".hostEnabled"); }
                if (Record.contains("hostReviewed") && !Record["hostReviewed"].isObject()) { Record["hostReviewed"] = QJsonObject{}; Report(QString("plugins.") + Format + ".hostReviewed"); }
                Valid.append(Record);
            }
            Plugins[Format] = Valid;
        }
        Document["plugins"] = Plugins;
        auto Appearance = Document["appearance"].toObject();
        auto Fonts = Appearance["fonts"].toObject();
        for (const auto* Role : {"menu", "dialog", "list"}) {
            auto Font = Fonts[Role].toObject();
            const auto Defaults = hc::defaults::FontDefaults(Role, true);
            const auto Path = "appearance.fonts." + QString::fromLatin1(Role);
            if (Font["family"].toString().isEmpty()) {
                Font["family"] = Defaults["family"];
                Report(Path + ".family");
            }
            const auto Size = hc::defaults::ReadFontPx(Font, Role);
            if (!Size || Font["pixelSize"].toInt() != Size || Font["pointSize"].toInt() != hc::defaults::FontPointSize(Size)) {
                hc::defaults::SetFontSize(Font, Defaults["pixelSize"].toInt());
                Report(Path + ".pixelSize");
            }
            Fonts[Role] = Font;
        }
        const auto Validate = [&](const QString& Section, const QString& Key, const QString& First, const QString& Second) {
            auto Record = Fonts[Section].toObject();
            if (Record[Key] == First || Record[Key] == Second) return;
            Record[Key] = First;
            Fonts[Section] = Record;
            Report("appearance.fonts." + Section + "." + Key);
        };
        Validate("list", "mode", "custom", "screen");
        Validate("menu", "mode", "screen", "custom");
        auto Menu = Fonts["menu"].toObject();
        if (const int Offset = Menu["offset"].toInt(5); Offset < -4 || Offset > 4) {
            Menu["offset"] = 0;
            Fonts["menu"] = Menu;
            Report("appearance.fonts.menu.offset");
        }
        const auto Areas = hc::defaults::FontAreas();
        for (auto It = Areas.begin(); It != Areas.end(); ++It) {
            const auto Key = It.key();
            if (Fonts["areas"].toObject()[Key] == "custom") {
                auto Font = Fonts[Key].toObject();
                const auto Path = "appearance.fonts." + Key;
                if (Font["family"].toString().isEmpty()) {
                    Font["family"] = hc::defaults::FontDefaults(Key)["family"];
                    Report(Path + ".family");
                }
                const int Size = hc::defaults::ClampedFontPx(Font, Key);
                if (Font["pixelSize"].toInt() != Size || Font["pointSize"].toInt() != hc::defaults::FontPointSize(Size)) {
                    hc::defaults::SetFontSize(Font, Size);
                    Report(Path + ".pixelSize");
                }
                Fonts[Key] = Font;
                continue;
            }
            Validate("areas", Key, It.value().toString(), Key == "documentChrome" ? "viewer" :
                (Key == "systemGrid" || Key == "otherColumns") ? "list" : "screen");
        }
        Appearance["fonts"] = hc::defaults::EffectiveFonts(Fonts);
        Document["appearance"] = Appearance;
    }
};
inline ConfigPaths Paths() { return ConfigPaths::Resolve(QCoreApplication::arguments(), QCoreApplication::applicationDirPath()); }
inline Repository& AppSettings() { static Repository Instance(Paths().directory_, Paths().legacy_); return Instance; }
// 작업공간은 설정과 같은 HyperCommander.json의 "workspace" 키에 저장한다.
inline JsonStore& WorkspaceSettings()
{
    static JsonStore Instance(ProfileConfig::FileName(Paths().directory_), hc::defaults::StoreDefaults(), nullptr, JsonStore::Scope::Standalone,
        ProfilePartition(true, Paths().directory_, Paths().legacy_));
    return Instance;
}
// Document preferences use the same directory but never migrate the commander's legacy locations.
inline ConfigPaths DocumentPaths() { return ConfigPaths::Resolve(QCoreApplication::arguments(), QCoreApplication::applicationDirPath(), {}, true); }
inline QStringList Strings(const QJsonValue& Value)
{ QStringList Result; for (const auto& Item : Value.toArray()) if (Item.isString()) Result.append(Item.toString()); return Result; }
inline QByteArray JsonBytes(const QJsonValue& Value) { return Value.isObject() ? QJsonDocument(Value.toObject()).toJson(QJsonDocument::Compact) : QByteArray{}; }
inline QJsonObject JsonObject(const QByteArray& Value) { return QJsonDocument::fromJson(Value).object(); }
}
