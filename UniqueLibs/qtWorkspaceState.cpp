#include "qtWorkspaceState.hpp"
#include "remote/panelLocation.hpp"
#include "quickFindSettings.hpp"
#include "commonLibs/layout/productLayout.hpp"
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QUuid>
#include <algorithm>

namespace hc::workspace {
namespace {
constexpr int MaxTabs = 64, MaxSelections = 10000, MaxHistory = 64, MaxBytes = 4 * 1024 * 1024;
QString NewId() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
bool Text(const QJsonValue& Value, int Limit = 32768) {
    return Value.isString() && Value.toString().size() <= Limit && !Value.toString().contains(QChar(0));
}
// Tabs store the absolute manifest path of their archive provider. Built-in manifests moved out of
// <ROOT>/BuiltInPlugin/<Name>/; map those to the current package so saved archive tabs still restore.
QString MigrateProvider(const QString& Provider) {
    static const std::pair<QLatin1StringView, const char*> Moved[] = {
        {QLatin1StringView("/BuiltInPlugin/IsoImage/"), hc::layout::IsoImagePackage},
        {QLatin1StringView("/BuiltInPlugin/SevenZip/"), hc::layout::SevenZipPackage},
        {QLatin1StringView("/BuiltInPlugin/AlzEgg/"), hc::layout::AlzEggPackage},
        {QLatin1StringView("/BuiltInPlugin/HyperViewer/"), hc::layout::HyperViewerPackage}};
    const auto Path = QDir::fromNativeSeparators(Provider);
    for (const auto& [Old, New] : Moved) {
        const auto At = Path.lastIndexOf(Old, -1, Qt::CaseInsensitive);
        const auto Name = At < 0 ? QString() : Path.mid(At + Old.size());
        if (!Name.isEmpty() && !Name.contains('/')) return Path.left(At + 1) + New + '/' + Name;
    }
    return Provider;
}
}
void RecordNavigation(TabState& Tab, const storage::Locator& Location, int RequestedIndex) {
    if (RequestedIndex >= 0 && RequestedIndex < Tab.history_.size() && Tab.history_[RequestedIndex] == Location) {
        Tab.historyIndex_ = RequestedIndex; return;
    }
    if (Tab.historyIndex_ >= 0 && Tab.historyIndex_ < Tab.history_.size() && Tab.history_[Tab.historyIndex_] == Location) return;
    Tab.history_.resize(std::clamp(Tab.historyIndex_ + 1, 0, int(Tab.history_.size())));
    Tab.history_.append(Location);
    if (Tab.history_.size() > MaxHistory) Tab.history_.removeFirst();
    Tab.historyIndex_ = int(Tab.history_.size()) - 1;
}
QJsonObject EncodeLocation(const storage::Locator& Location) {
    // Store the escaped URI, including nested member bytes that are not UTF-8.
    if (remote::panel::IsRemote(Location))
        return {{"kind", int(Location.kind_)}, {"root", remote::panel::Path(Location)}, {"nesting", QJsonArray{}}};
    QJsonArray Hops;
    for (const auto& Hop : Location.nesting_) Hops.append(QJsonObject{{"provider", QString::fromStdString(Hop.provider_)}, {"entry", QString::fromStdString(Hop.entry_)}});
    return {{"kind", int(Location.kind_)}, {"root", QString::fromStdString(Location.root_)}, {"nesting", Hops}};
}
std::optional<storage::Locator> DecodeLocation(const QJsonObject& Object) {
    const auto Kind = Object.value("kind");
    if (!Kind.isDouble() || Kind.toDouble() != Kind.toInt(-1) || Kind.toInt() < 0 || Kind.toInt() > int(storage::LocatorKind::Plugin) || !Text(Object.value("root"))) return {};
    storage::Locator Result{storage::LocatorKind(Kind.toInt()), Object.value("root").toString().toStdString()};
    if (!Object.value("nesting").isArray() || Object.value("nesting").toArray().size() > 32) return {};
    if (remote::panel::IsRemote(Result)) {
        const auto Parsed = remote::panel::ParsePath(Object["root"].toString());
        if (!Parsed || Parsed->kind_ != Result.kind_ || !Object["nesting"].toArray().isEmpty()) return {};
        return Parsed;
    }
    for (const auto& Value : Object.value("nesting").toArray()) {
        if (!Value.isObject()) return {};
        const auto Hop = Value.toObject();
        if (!Text(Hop.value("provider"), 1024) || !Text(Hop.value("entry"))) return {};
        Result.nesting_.push_back({Hop.value("provider").toString().toStdString(), Hop.value("entry").toString().toStdString()});
    }
    return Result;
}
QString LocationKey(const storage::Locator& Location) {
    return QString::fromUtf8(QJsonDocument(EncodeLocation(Location)).toJson(QJsonDocument::Compact));
}
QString PluginPath(const storage::Locator& Location) {
    auto Path = QString::fromStdString(Location.root_);
    if (Location.kind_ == storage::LocatorKind::Plugin && Location.root_.starts_with("git://")) return Path;
    if (remote::panel::IsRemote(Location)) return remote::panel::Path(Location);
    const auto Scheme = Path.indexOf("://");
    if (Scheme >= 0) { const auto Slash = Path.indexOf('/', Scheme + 3); Path = Slash < 0 ? "/" : Path.mid(Slash); }
    else if (Path.startsWith("wfx:") || Path.startsWith("dopus:")) {
        const auto End = Path.indexOf(':', Path.indexOf(':') + 1);
        if (End < 0) return {}; Path = Path.mid(End + 1);
    }
    Path.replace('/', '\\');
    if (!Path.startsWith('\\') || Path.startsWith("\\\\")) return {};
    for (const auto& Part : Path.split('\\')) if (Part == "." || Part == "..") return {};
    return Path;
}
storage::Locator RecoveryParentLocation(const storage::Locator& Location)
{
    using storage::LocatorKind;
    const storage::Locator Drives{LocatorKind::Shell, "::{20D04FE0-3AEA-1069-A2D8-08002B30309D}"};
    if (remote::panel::IsRemote(Location)) return remote::panel::Up(Location).value_or(Drives);
    if (Location.kind_ == LocatorKind::Shell && Location.root_ == Drives.root_)
        return {LocatorKind::Shell, "::{00021400-0000-0000-C000-000000000046}"};
    if (Location.kind_ != LocatorKind::Local && Location.kind_ != LocatorKind::Smb && Location.kind_ != LocatorKind::Archive)
        return Drives;
    auto Path = QDir::fromNativeSeparators(QString::fromStdString(Location.root_));
    if (Path.startsWith("//?/UNC/", Qt::CaseInsensitive)) Path = "//" + Path.mid(8);
    else if (Path.startsWith("//?/")) Path = Path.mid(4);
    Path = QDir::cleanPath(Path);
    while (Path.endsWith('/') && Path.size() > 3) Path.chop(1);
    const auto Slash = Path.lastIndexOf('/');
    if (Path.size() >= 3 && Path[0].isLetter() && Path[1] == ':' && Path[2] == '/') {
        if (Path.size() == 3) return Drives;
        const auto Parent = Slash == 2 ? Path.left(3) : Path.left(Slash);
        return {LocatorKind::Local, QDir::toNativeSeparators(Parent).toStdString()};
    }
    if (Path.startsWith("//") && Slash > 1)
        return {LocatorKind::Smb, QDir::toNativeSeparators(Path.left(Slash)).toStdString()};
    return Drives;
}

QString SelectionKey(const storage::EntrySnapshot& Entry) {
    if (remote::panel::IsRemote(Entry.locator_)) return LocationKey(Entry.locator_);
    if (Entry.locator_.kind_ == storage::LocatorKind::Plugin) {
        auto Location = Entry.locator_; Location.root_ = PluginPath(Location).toStdString();
        return LocationKey(Location);
    }
    if (Entry.id_.scope_ == storage::IdentityScope::Persistent)
        return QString::fromUtf8(QJsonDocument(QJsonArray{QString::fromStdString(Entry.id_.providerId_.value_), QString::fromStdString(Entry.id_.key_)}).toJson(QJsonDocument::Compact));
    return LocationKey(Entry.locator_);
}
namespace {
// 문자열 길이를 씨앗에 섞어 이어 붙인 구간이 경계만 다른 경우를 구분한다.
quint64 HashText(quint64 Seed, std::string_view Text) {
    return qHashBits(Text.data(), Text.size(), size_t(Seed ^ (quint64(Text.size()) * 0x9E3779B97F4A7C15ULL)));
}
}
quint64 DirectoryIndex::KeyHash(const QString& Key) {
    return qHashBits(Key.constData(), size_t(Key.size()) * sizeof(QChar), size_t(0x7FEB352D4C3A9B1DULL));
}
DirectoryIndex::Stamp DirectoryIndex::Stamp::Of(const storage::EntrySnapshot& Entry) {
    // 항목 비교(ResourceId · Locator의 ==)와 같은 범위를 해시로 줄인다. 수정 판의 유무도 구분한다.
    Stamp Result;
    auto Id = HashText(0x51ED270B27AA0D4BULL ^ quint64(Entry.id_.scope_), Entry.id_.providerId_.value_);
    Id = HashText(Id, Entry.id_.key_);
    Result.revision_ = Entry.id_.revision_.has_value();
    Result.id_ = HashText(Id ^ (Result.revision_ ? 0x1ULL : 0x2ULL), Result.revision_ ? std::string_view(Entry.id_.revision_->token_) : std::string_view{});
    auto Where = HashText(0x2545F4914F6CDD1DULL ^ quint64(Entry.locator_.kind_), Entry.locator_.root_);
    for (const auto& Hop : Entry.locator_.nesting_) { Where = HashText(Where, Hop.provider_); Where = HashText(Where, Hop.entry_); }
    Result.locator_ = Where ^ quint64(Entry.locator_.nesting_.size());
    Result.size_ = Entry.size_; Result.modified_ = Entry.modifiedUtcMs_; Result.attributes_ = Entry.attributes_;
    return Result;
}
DirectoryIndex::Prepared DirectoryIndex::Prepare(const std::vector<storage::EntrySnapshot>& Entries) {
    Prepared Next; Next.reserve(qsizetype(Entries.size()));
    int Row = 0;
    for (const auto& Entry : Entries) Next.insert(KeyHash(SelectionKey(Entry)), Record{Stamp::Of(Entry), Row++});
    return Next;
}
void DirectoryIndex::PublishPrepared(Prepared Next) {
    // Keep values that arrived while the worker was preparing the new index.
    for (auto It = valued_.begin(); It != valued_.end();) {
        const auto Previous = records_.constFind(It.key());
        const auto Current = Next.constFind(It.key());
        if (Previous == records_.cend() || Current == Next.cend() || !Current->stamp_.revision_ || Previous->stamp_.id_ != Current->stamp_.id_
            || Previous->stamp_.locator_ != Current->stamp_.locator_ || Previous->stamp_.size_ != Current->stamp_.size_
            || Previous->stamp_.modified_ != Current->stamp_.modified_) {
            It = valued_.erase(It);
            continue;
        }
        ++It;
    }
    records_ = std::move(Next); ++generation_;
}
void DirectoryIndex::Publish(const std::vector<storage::EntrySnapshot>& Entries) {
    PublishPrepared(Prepare(Entries));
}
void DirectoryIndex::Append(const std::vector<storage::EntrySnapshot>& Entries, int FirstRow) {
    records_.reserve(records_.size() + qsizetype(Entries.size()));
    for (const auto& Entry : Entries) {
        const auto Key = KeyHash(SelectionKey(Entry));
        valued_.remove(Key);
        records_.insert(Key, Record{Stamp::Of(Entry), FirstRow++});
    }
}
void DirectoryIndex::Replace(const storage::EntrySnapshot& Entry) {
    const auto Key = KeyHash(SelectionKey(Entry));
    const auto Match = records_.find(Key);
    if (Match == records_.end()) return;
    valued_.remove(Key);
    Match->stamp_ = Stamp::Of(Entry);
    ++generation_;
}
bool DirectoryIndex::Put(const storage::EntrySnapshot& Entry, const QMap<QString, QString>& Values, quint64 Generation) {
    // A refresh may finish while metadata is being queried. An unchanged
    // revision still describes the same content; unversioned entries require
    // the exact snapshot generation to prevent delayed results being reused.
    if (Generation == 0 || Generation > generation_ || (Generation != generation_ && !Entry.id_.revision_)) return false;
    const auto Key = KeyHash(SelectionKey(Entry));
    const auto Found = records_.constFind(Key);
    const auto Current = Stamp::Of(Entry);
    if (Found == records_.cend() || Found->stamp_.id_ != Current.id_ || Found->stamp_.locator_ != Current.locator_
        || Found->stamp_.size_ != Current.size_ || Found->stamp_.modified_ != Current.modified_
        || Found->stamp_.attributes_ != Current.attributes_) return false;
    auto& Item = valued_[Key];
    for (auto It = Values.begin(); It != Values.end(); ++It) Item.values_.insert(It.key(), It.value());
    if (Item.values_.isEmpty()) valued_.remove(Key);
    else if (Item.id_.empty()) Item.id_ = storage::Serialize(Entry.id_);
    return true;
}
QMap<QString, QString> DirectoryIndex::Metadata(const storage::EntrySnapshot& Entry) const {
    const auto Key = KeyHash(SelectionKey(Entry));
    const auto Found = records_.constFind(Key);
    if (Found == records_.cend()) return {};
    const auto Current = Stamp::Of(Entry);
    if (Found->stamp_.id_ != Current.id_ || Found->stamp_.locator_ != Current.locator_) return {};
    const auto Item = valued_.constFind(Key);
    return Item == valued_.cend() ? QMap<QString, QString>{} : Item->values_;
}
bool DirectoryIndex::Matches(const storage::EntrySnapshot& Entry, const QString& Query, const QString& Match) const {
    if (Query.isEmpty()) return true;
    const bool Korean = Match == "korean:fields";
    if (!Match.isEmpty() && !Korean)
        return quickfind::Matches(QString::fromStdString(Entry.name_), Query, Match);
    const auto Contains = [Korean](const QString& Text, const QString& Term) {
        return Text.contains(Term, Qt::CaseInsensitive)
            || (Korean && quickfind::HasInitials(Term) && quickfind::Matches(Text, Term, "korean:contains"));
    };
    auto Fields = Metadata(Entry);
    Fields.insert("name", QString::fromStdString(Entry.name_));
    Fields.insert("type", Entry.directory_ ? "folder" : "file");
    Fields.insert("size", QString::number(Entry.size_));
    Fields.insert("path", QString::fromStdString(Entry.locator_.root_));
    const auto Name = QString::fromStdString(Entry.name_);
    Fields.insert("ext", !Entry.directory_ && Name.contains('.') ? Name.section('.', -1) : QString{});
    QString All; for (auto It = Fields.begin(); It != Fields.end(); ++It) All += It.value() + '\n';
    // Space-separated terms are ANDed. Field:value matches native or loaded
    // plugin metadata; unknown fields cannot accidentally match another column.
    for (const auto& Term : Query.split(' ', Qt::SkipEmptyParts)) {
        const auto Colon = Term.indexOf(':');
        if (Colon <= 0) { if (!Contains(All, Term)) return false; continue; }
        const auto Field = Term.left(Colon), Value = Term.mid(Colon + 1);
        bool Matched = false;
        for (auto It = Fields.begin(); It != Fields.end(); ++It)
            if (It.key().compare(Field, Qt::CaseInsensitive) == 0 && Contains(It.value(), Value)) { Matched = true; break; }
        if (!Matched) return false;
    }
    return true;
}
QJsonObject MergeView(const QJsonObject& Parent, const QJsonObject& Override) {
    auto Result = Parent;
    for (auto It = Override.begin(); It != Override.end(); ++It)
        Result[It.key()] = It.value().isObject() && Result.value(It.key()).isObject()
            ? QJsonValue(MergeView(Result.value(It.key()).toObject(), It.value().toObject())) : QJsonValue(It.value());
    return Result;
}
namespace {
// 저장된 탭 하나를 읽는다. 돌려주는 글이 비어 있지 않으면 읽지 못한 까닭이다.
QString ReadTab(const QJsonObject& TabObject, bool Legacy, TabState& Tab) {
    if (Legacy) {
        if (!Text(TabObject.value("path"))) return QStringLiteral("workspace-invalid-location");
        const auto Path = TabObject.value("path").toString();
        if (remote::panel::IsRemote(Path)) return QStringLiteral("workspace-invalid-location");
        Tab.location_ = {Path.startsWith("\\\\") ? storage::LocatorKind::Smb : storage::LocatorKind::Local, Path.toStdString()};
        Tab.id_ = NewId();
    } else {
        if (!TabObject.value("location").isObject()) return QStringLiteral("workspace-invalid-location");
        const auto Location = DecodeLocation(TabObject.value("location").toObject());
        if (!Location || !Text(TabObject.value("id"), 128)) return QStringLiteral("workspace-invalid-location");
        Tab.location_ = *Location; Tab.id_ = TabObject.value("id").toString();
    }
    if (TabObject.contains("provider") && !Text(TabObject.value("provider"), 2048)) return QStringLiteral("workspace-invalid-provider");
    Tab.provider_ = MigrateProvider(TabObject.value("provider").toString());
    if (TabObject.contains("nativeRoot") && !Text(TabObject.value("nativeRoot"))) return QStringLiteral("workspace-invalid-provider-root");
    Tab.nativeRoot_ = TabObject.value("nativeRoot").toString();
    if (TabObject.contains("selection")) {
        if (!TabObject.value("selection").isArray() || TabObject.value("selection").toArray().size() > MaxSelections) return QStringLiteral("workspace-selection-limit");
        for (const auto& Selection : TabObject.value("selection").toArray()) {
            if (!Text(Selection, 131072)) return QStringLiteral("workspace-invalid-selection");
            Tab.selection_.append(Selection.toString());
        }
    }
    if (TabObject.contains("focus") && !Text(TabObject.value("focus"), 131072)) return QStringLiteral("workspace-invalid-focus");
    Tab.focus_ = TabObject.value("focus").toString();
    if (TabObject.contains("view") && !TabObject.value("view").isObject()) return QStringLiteral("workspace-invalid-view");
    Tab.view_ = TabObject.value("view").toObject();
    if (TabObject.contains("historyConnections")) {
        if (!TabObject.value("historyConnections").isObject()) return QStringLiteral("workspace-invalid-history-connections");
        Tab.historyConnections_ = TabObject.value("historyConnections").toObject();
        if (Tab.historyConnections_.size() > MaxHistory) return QStringLiteral("workspace-history-limit");
        for (auto It = Tab.historyConnections_.begin(); It != Tab.historyConnections_.end(); ++It) {
            if (It.key().size() > 131072 || !It.value().isObject() || !Text(It.value().toObject().value("provider"), 2048)
                || !Text(It.value().toObject().value("nativeRoot"))) return QStringLiteral("workspace-invalid-history-connection");
            auto Connection = It.value().toObject();
            Connection["provider"] = MigrateProvider(Connection["provider"].toString()); It.value() = Connection;
        }
    }
    if (TabObject.contains("history")) {
        if (!TabObject.value("history").isArray() || TabObject.value("history").toArray().size() > MaxHistory) return QStringLiteral("workspace-history-limit");
        for (const auto& Entry : TabObject.value("history").toArray()) {
            if (!Entry.isObject()) return QStringLiteral("workspace-invalid-history");
            const auto Location = DecodeLocation(Entry.toObject()); if (!Location) return QStringLiteral("workspace-invalid-history");
            Tab.history_.append(*Location);
        }
    }
    Tab.historyIndex_ = int(Tab.history_.size()) - 1;
    if (TabObject.contains("historyIndex")) {
        const auto Cursor = TabObject.value("historyIndex");
        if (!Cursor.isDouble() || Cursor.toDouble() != Cursor.toInt(-2) || Cursor.toInt() < -1 || Cursor.toInt() >= Tab.history_.size()) return QStringLiteral("workspace-invalid-history-index");
        Tab.historyIndex_ = Cursor.toInt();
    }
    Tab.name_ = Text(TabObject.value("name"), MaxTabName) ? TabObject.value("name").toString().trimmed() : QString{};
    if (const auto Color = TabObject.value("color").toInt(); Color > 0 && Color <= MaxTabColor) Tab.color_ = Color;
    if (const auto Lock = TabObject.value("lock").toObject(); Lock.value("kind") == "closed" || Lock.value("kind") == "open")
        if (const auto Location = DecodeLocation(Lock.value("location").toObject()); Location && Text(Lock.value("provider"), 2048) && Text(Lock.value("nativeRoot")))
            Tab.lock_ = {Lock.value("kind") == "open" ? TabLockKind::Open : TabLockKind::Closed, *Location, MigrateProvider(Lock.value("provider").toString()),
                Lock.value("nativeRoot").toString(), Text(Lock.value("focus"), 131072) ? Lock.value("focus").toString() : QString{}};
    return {};
}
}
QJsonObject EncodeTab(const TabState& Tab) {
    QJsonArray History; for (const auto& Location : Tab.history_) History.append(EncodeLocation(Location));
    QJsonObject Result{{"id", Tab.id_}, {"location", EncodeLocation(Tab.location_)}, {"provider", Tab.provider_}, {"nativeRoot", Tab.nativeRoot_},
        {"selection", QJsonArray::fromStringList(Tab.selection_)}, {"focus", Tab.focus_}, {"view", Tab.view_}, {"history", History}, {"historyConnections", Tab.historyConnections_}, {"historyIndex", Tab.historyIndex_}};
    if (!Tab.name_.isEmpty()) Result["name"] = Tab.name_;
    if (Tab.color_ > 0) Result["color"] = Tab.color_;
    if (Tab.lock_.kind_ != TabLockKind::None) Result["lock"] = QJsonObject{{"kind", Tab.lock_.kind_ == TabLockKind::Open ? "open" : "closed"},
        {"location", EncodeLocation(Tab.lock_.location_)}, {"provider", Tab.lock_.provider_}, {"nativeRoot", Tab.lock_.nativeRoot_}, {"focus", Tab.lock_.focus_}};
    return Result;
}
std::optional<TabState> DecodeTab(const QJsonObject& Object, QString* Error) {
    TabState Result;
    auto Problem = ReadTab(Object, false, Result);
    if (Problem.isEmpty() && Result.id_.isEmpty()) Problem = QStringLiteral("workspace-duplicate-tab");
    if (Error) *Error = Problem;
    return Problem.isEmpty() ? std::optional(std::move(Result)) : std::nullopt;
}
bool SamePlace(const storage::Locator& A, const storage::Locator& B) {
    using storage::LocatorKind;
    if (LocationKey(A) == LocationKey(B)) return true;
    if (A.kind_ != B.kind_ || A.nesting_.size() != B.nesting_.size() || remote::panel::IsRemote(A) || remote::panel::IsRemote(B)) return false;
    if (A.kind_ == LocatorKind::Plugin) return false;
    const auto Plain = [](const std::string& Value, bool Folder) {
        auto Path = QDir::fromNativeSeparators(QString::fromStdString(Value));
        if (Path.startsWith("//?/UNC/", Qt::CaseInsensitive)) Path = "//" + Path.mid(8);
        else if (Path.startsWith("//?/")) Path = Path.mid(4);
        while (Path.endsWith('/') && Path.size() > (Folder ? 3 : 1)) Path.chop(1);
        return Path;
    };
    if (Plain(A.root_, true).compare(Plain(B.root_, true), Qt::CaseInsensitive) != 0) return false;
    // 압축 파일 안은 대소문자를 가리는 형식이 있다.
    for (std::size_t Level = 0; Level < A.nesting_.size(); ++Level)
        if (A.nesting_[Level].provider_ != B.nesting_[Level].provider_ || Plain(A.nesting_[Level].entry_, false) != Plain(B.nesting_[Level].entry_, false)) return false;
    return true;
}
QByteArray Encode(const State& Value) {
    const auto Pane = [](const PaneState& Input) {
        QJsonArray Tabs;
        for (const auto& Tab : Input.tabs_) Tabs.append(EncodeTab(Tab));
        return QJsonObject{{"active", Input.active_}, {"tabs", Tabs}};
    };
    QJsonObject Result{{"version", 2}, {"id", Value.id_}, {"left", Pane(Value.left_)}, {"right", Pane(Value.right_)},
        {"activePane", Value.activePane_}, {"geometry", QString::fromLatin1(Value.geometry_.toBase64())},
        {"layout", QString::fromLatin1(Value.layout_.toBase64())}, {"defaults", Value.defaults_}, {"commandHistory", QJsonArray::fromStringList(Value.commandHistory_)}};
    if (!Value.solo_.isEmpty()) Result["solo"] = Value.solo_;
    return QJsonDocument(Result).toJson(QJsonDocument::Compact);
}
Loaded Decode(const QByteArray& Bytes) {
    Loaded Result; Result.original_ = Bytes; Result.exists_ = true;
    const auto Fail = [&](const QString& Code) { Result.writable_ = false; Result.error_ = Code; return Result; };
    if (Bytes.size() > MaxBytes) return Fail("workspace-size-limit");
    QJsonParseError Error; const auto Document = QJsonDocument::fromJson(Bytes, &Error);
    if (Error.error != QJsonParseError::NoError || !Document.isObject()) return Fail("workspace-invalid-json");
    const auto Root = Document.object(); const auto Version = Root.value("version");
    if (!Version.isDouble() || (Version.toDouble() != 1 && Version.toDouble() != 2)) return Fail("workspace-unsupported-version");
    const bool Legacy = Version.toInt() == 1;
    if (!Text(Root.value("id"), 128) || Root.value("id").toString().isEmpty()) return Fail("workspace-invalid-id");
    Result.state_.id_ = Root.value("id").toString();
    if (!Root.value("activePane").isDouble() || (Root.value("activePane").toDouble() != 0 && Root.value("activePane").toDouble() != 1)) return Fail("workspace-invalid-pane");
    Result.state_.activePane_ = Root.value("activePane").toInt();
    QSet<QString> Ids;
    for (const auto& Name : {QString("left"), QString("right")}) {
        if (!Root.value(Name).isObject()) return Fail("workspace-invalid-pane");
        const auto Object = Root.value(Name).toObject();
        auto& Pane = Name == "left" ? Result.state_.left_ : Result.state_.right_;
        if (!Object.value("tabs").isArray()) return Fail("workspace-invalid-tabs");
        const auto Tabs = Object.value("tabs").toArray();
        if (Tabs.isEmpty() || Tabs.size() > MaxTabs || !Object.value("active").isDouble()) return Fail("workspace-invalid-tabs");
        Pane.active_ = Object.value("active").toInt(-1);
        if (Pane.active_ < 0 || Pane.active_ >= Tabs.size() || Object.value("active").toDouble() != Pane.active_) return Fail("workspace-invalid-active-tab");
        for (const auto& Item : Tabs) {
            if (!Item.isObject()) return Fail("workspace-invalid-tab");
            TabState Tab;
            if (const auto Problem = ReadTab(Item.toObject(), Legacy, Tab); !Problem.isEmpty()) return Fail(Problem);
            if (Tab.id_.isEmpty() || Ids.contains(Tab.id_)) return Fail("workspace-duplicate-tab");
            Ids.insert(Tab.id_);
            Pane.tabs_.append(std::move(Tab));
        }
    }
    for (const auto& Key : {QString("geometry"), QString("layout")}) {
        if (!Root.contains(Key)) continue;
        if (!Text(Root.value(Key), 262144)) return Fail("workspace-invalid-layout");
        const auto Decoded = QByteArray::fromBase64Encoding(Root.value(Key).toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
        if (!Decoded) return Fail("workspace-invalid-layout");
        (Key == "geometry" ? Result.state_.geometry_ : Result.state_.layout_) = Decoded.decoded;
    }
    if (Root.contains("defaults") && !Root.value("defaults").isObject()) return Fail("workspace-invalid-defaults");
    if (Root.contains("commandHistory")) {
        if (!Root.value("commandHistory").isArray() || Root.value("commandHistory").toArray().size() > 100) return Fail("workspace-invalid-command-history");
        for (const auto& Command : Root.value("commandHistory").toArray()) {
            if (!Text(Command, 32768)) return Fail("workspace-invalid-command-history");
            Result.state_.commandHistory_.append(Command.toString());
        }
    }
    Result.state_.defaults_ = Root.value("defaults").toObject();
    // 보기 상태라서 형식이 다르면 버리고 양쪽 보기로 시작한다. 작업공간 전체를 못 읽게 하지 않는다.
    Result.state_.solo_ = Root.value("solo").toObject();
    return Result;
}
Loaded Load(hc::settings::JsonStore& Settings) {
    if (!Settings.Writable()) { Loaded Result; Result.writable_ = false; Result.error_ = Settings.Error(); return Result; }
    if (!Settings.Object().contains("workspace")) return {};
    return Decode(hc::settings::JsonBytes(Settings.Object()["workspace"]));
}
bool Save(hc::settings::JsonStore& Settings, Loaded& Previous, const State& Value) {
    if (!Previous.writable_) return false;
    const auto Bytes = Encode(Value);
    if (!Decode(Bytes).writable_) { Previous.error_ = "workspace-invalid-state"; return false; }
    const auto Current = hc::settings::JsonBytes(Settings.Object()["workspace"]);
    if (Current != Previous.original_ && (Previous.pending_.isEmpty() || Current != Previous.pending_)) {
        Previous.error_ = "workspace-changed-in-another-window"; return false;
    }
    auto Next = Settings.Object(); Next["workspace"] = hc::settings::JsonObject(Bytes);
    if (!Settings.Replace(Next)) { Previous.pending_ = Bytes; Previous.error_ = Settings.Error(); return false; }
    Previous = Decode(Bytes); return true;
}
}
