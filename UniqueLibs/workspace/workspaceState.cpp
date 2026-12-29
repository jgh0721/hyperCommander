#include "stdafx.h"
#include "workspaceState.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLockFile>
#include <QSaveFile>
#include <QUuid>
#include <algorithm>

namespace hc::workspace {
namespace {
constexpr int Limit = 4 * 1024 * 1024, TabLimit = 64;
constexpr auto TerminalKey = "hc.workspace.terminal";
constexpr auto DetailKey = "hc.workspace.detail";
constexpr auto ViewerKey = "hc.workspace.viewerSession";

QString uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
bool text(const QJsonValue& Value, int Max = 128) {
    return Value.isString() && Value.toString().size() <= Max && !Value.toString().contains(QChar::Null);
}
bool identity(const QJsonValue& Value) { return text(Value) && !Value.toString().trimmed().isEmpty(); }
bool unique(QSet<QString>& Seen, const QString& Id) {
    if (!identity(Id) || Seen.contains(Id)) return false;
    Seen.insert(Id);
    return true;
}
std::optional<Terminal> terminal(const QJsonObject& Object) {
    if (Object.size() != 3 || !text(Object["connection"]) || !text(Object["folder"], 32768) ||
        !text(Object["profile"], 256)) return {};
    return Terminal{Object["connection"].toString(), Object["folder"].toString(), Object["profile"].toString()};
}

QJsonObject encodeTab(const TabState& Tab) {
    if (Tab.view_.contains(TerminalKey)) {
        // 셸 출력이나 실행 명령이 보기 기록에 섞여도 연결 정보 외에는 저장하지 않는다.
        const auto Info = TerminalOf(Tab);
        if (!Info) return {};
        QJsonObject Object{{"id", Tab.id_}, {"terminal", Tab.view_[TerminalKey]}};
        if (!Tab.name_.isEmpty()) Object["name"] = Tab.name_;
        if (Tab.color_) Object["color"] = Tab.color_;
        return Object;
    }
    auto Copy = Tab;
    QJsonObject Extras;
    if (Copy.view_.contains(DetailKey)) Extras["detail"] = Copy.view_.take(DetailKey);
    if (Copy.view_.contains(ViewerKey)) Extras["viewerSession"] = Copy.view_.take(ViewerKey);
    auto Object = EncodeTab(Copy);
    for (auto It = Extras.begin(); It != Extras.end(); ++It) Object.insert(It.key(), It.value());
    return Object;
}

std::optional<TabState> readTab(const QJsonObject& Object) {
    if (Object.contains("terminal")) {
        const auto Info = terminal(Object["terminal"].toObject());
        if (!Info || !identity(Object["id"]) || (Object.contains("name") && !text(Object["name"], MaxTabName))) return {};
        TabState Tab;
        Tab.id_ = Object["id"].toString();
        Tab.name_ = Object["name"].toString();
        Tab.color_ = Object.value("color").toInt(0);
        if (Tab.color_ < 0 || Tab.color_ > MaxTabColor) return {};
        SetTerminal(Tab, *Info);
        return Tab;
    }
    auto Tab = DecodeTab(Object);
    if (!Tab || Tab->view_.contains(TerminalKey) || Tab->view_.contains(DetailKey) || Tab->view_.contains(ViewerKey)) return {};
    if (Object.contains("detail")) {
        if (!Object["detail"].isObject() || Object["detail"].toJson(QJsonValue::JsonFormat::Compact).size() > 256 * 1024) return {};
        SetDetail(*Tab, Object["detail"].toObject());
    }
    if (Object.contains("viewerSession")) {
        if (!identity(Object["viewerSession"])) return {};
        SetViewerSession(*Tab, Object["viewerSession"].toString());
    }
    return Tab;
}

QJsonArray encodePanels(const QVector<Panel>& Panels) {
    QJsonArray Array;
    for (const auto& P : Panels) {
        QJsonArray Tabs;
        for (const auto& Tab : P.tabs_) Tabs.append(encodeTab(Tab));
        Array.append(QJsonObject{{"id", P.id_}, {"name", P.name_}, {"columnKey", P.columnKey_},
                                 {"tabs", Tabs}, {"active", P.active_}});
    }
    return Array;
}

bool readPanels(const QJsonArray& Array, QVector<Panel>& Panels, QSet<QString>& Seen) {
    if (Array.isEmpty() || Array.size() > PanelLayout::MaxPanels) return false;
    for (const auto& Value : Array) {
        const auto Object = Value.toObject();
        Panel P;
        P.id_ = Object["id"].toString();
        if (!unique(Seen, P.id_) || !identity(Object["columnKey"]) ||
            (Object.contains("name") && !text(Object["name"], 200))) return false;
        P.name_ = Object["name"].toString();
        P.columnKey_ = Object["columnKey"].toString();
        P.active_ = Object["active"].toInt(-1);
        const auto Tabs = Object["tabs"].toArray();
        if (Tabs.isEmpty() || Tabs.size() > TabLimit || P.active_ < 0 || P.active_ >= Tabs.size()) return false;
        for (const auto& Entry : Tabs) {
            auto Tab = readTab(Entry.toObject());
            if (!Tab || !unique(Seen, Tab->id_)) return false;
            P.tabs_.append(std::move(*Tab));
        }
        Panels.append(std::move(P));
    }
    return true;
}

bool readGeometry(const QJsonValue& Value, QByteArray& Bytes) {
    if (Value.isUndefined()) return true;
    if (!text(Value, 262144)) return false;
    auto Raw = QByteArray::fromBase64Encoding(Value.toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
    if (!Raw) return false;
    Bytes = std::move(Raw.decoded);
    return true;
}

QJsonArray rectangle(const QRect& R) { return {R.x(), R.y(), R.width(), R.height()}; }
QRect readRectangle(const QJsonValue& Value) {
    const auto A = Value.toArray();
    if (A.size() != 4) return {};
    // 손상된 좌표 때문에 오른쪽 끝이나 중심 좌표 계산이 넘치지 않게 한다.
    for (const auto& N : A) {
        const auto Coordinate = N.toInt(1000001);
        if (Coordinate < -1000000 || Coordinate > 1000000) return {};
    }
    if (A[2].toInt() <= 0 || A[3].toInt() <= 0) return {};
    return {A[0].toInt(), A[1].toInt(), A[2].toInt(), A[3].toInt()};
}

QJsonObject encodePlace(const QByteArray& Geometry, const WindowPosition& Position) {
    QJsonObject Object{{"geometry", QString::fromLatin1(Geometry.toBase64())}};
    if (Position.frame_.isValid()) {
        Object["frame"] = rectangle(Position.frame_);
        Object["screen"] = Position.work_.screen_;
        Object["area"] = rectangle(Position.work_.area_);
    }
    return Object;
}

bool readPlace(const QJsonObject& Object, QByteArray& Geometry, WindowPosition& Position) {
    if (!readGeometry(Object["geometry"], Geometry)) return false;
    if (!Object.contains("frame")) return Object.contains("geometry");
    Position = {readRectangle(Object["frame"]), {Object["screen"].toString(), readRectangle(Object["area"])}};
    return text(Object["screen"], 512) && Position.frame_.isValid() && Position.work_.area_.isValid();
}

QJsonObject encodeWorkspace(const Workspace& W) {
    QJsonObject Object{{"id", W.id_}, {"name", W.name_}, {"icon", W.icon_}, {"layout", W.layout_.Encode()},
                       {"panels", encodePanels(W.panels_)}, {"activePanel", W.activePanel_}, {"target", W.target_},
                       {"solo", W.solo_}, {"startup", W.startup_ == Startup::Fixed ? "fixed" : "last"}};
    if (!W.fixed_.isEmpty()) Object["fixed"] = encodePanels(W.fixed_);
    if (!W.window_.isEmpty() || W.position_.frame_.isValid()) Object["window"] = encodePlace(W.window_, W.position_);
    return Object;
}

std::optional<Workspace> readWorkspace(const QJsonObject& Object, QSet<QString>& Ids, QStringList& Dropped) {
    Workspace W;
    W.id_ = Object["id"].toString();
    W.name_ = Object["name"].toString();
    W.icon_ = Object["icon"].toString();
    if (!unique(Ids, W.id_) || !text(Object["name"], 200) || W.name_.trimmed().isEmpty() || !identity(W.icon_) ||
        !readPanels(Object["panels"].toArray(), W.panels_, Ids)) return {};
    QStringList Panels;
    for (const auto& P : std::as_const(W.panels_)) Panels.append(P.id_);
    auto Layout = PanelLayout::Decode(Object["layout"].toObject(), Panels);
    W.activePanel_ = Object["activePanel"].toString();
    W.target_ = Object["target"].toString();
    if (!Layout || !Panels.contains(W.activePanel_) || (Object.contains("target") && !text(Object["target"])) ||
        (!W.target_.isEmpty() && !Panels.contains(W.target_))) return {};
    W.layout_ = std::move(*Layout);
    W.solo_ = Object["solo"].toObject();
    if (Object["startup"] == "fixed") W.startup_ = Startup::Fixed;
    else if (Object.contains("startup") && Object["startup"] != "last") return {};
    if (Object.contains("fixed") || W.startup_ == Startup::Fixed) {
        // 정한 탭은 같은 탭의 과거 사본이므로 현재 목록과 별도로 중복 검사한다.
        QSet<QString> Fixed;
        if (!readPanels(Object["fixed"].toArray(), W.fixed_, Fixed)) return {};
    }
    if (Object.contains("window") && !readPlace(Object["window"].toObject(), W.window_, W.position_)) {
        W.window_.clear();
        W.position_ = {};
        Dropped.append("workspaces[].window");
    }
    return W;
}

const WindowState* primary(const Session& S) {
    if (S.windows_.isEmpty()) return nullptr;
    if (S.windows_.size() == 1 && S.implicitWindow_ && S.windows_.first() == *S.implicitWindow_) return nullptr;
    for (const auto& Window : S.windows_) if (Window.first_) return &Window;
    return &S.windows_.first();
}

void readWindows(const QJsonValue& Value, LoadedSession& Loaded, const QSet<QString>& Workspaces) {
    auto& S = Loaded.state_;
    QSet<QString> Ids, Visible;
    bool First = false, Dropped = !Value.isUndefined() && Value.toArray().isEmpty();
    for (const auto& Item : Value.toArray()) {
        const auto Object = Item.toObject();
        WindowState W;
        W.id_ = Object["id"].toString();
        W.current_ = Object["current"].toString();
        if (!identity(W.id_) || Ids.contains(W.id_) || !Workspaces.contains(W.current_) || Visible.contains(W.current_) ||
            !Object["first"].isBool() || !readPlace(Object, W.geometry_, W.position_)) {
            Dropped = true;
            continue;
        }
        Ids.insert(W.id_);
        Visible.insert(W.current_);
        W.first_ = Object["first"].toBool();
        W.minimized_ = Object["minimized"].toBool();
        if (W.first_ && First) {
            W.first_ = false;
            Dropped = true;
        }
        First |= W.first_;
        W.previous_ = Object["previous"].toString();
        if (!Workspaces.contains(W.previous_)) {
            if (Object.contains("previous") && Object["previous"] != "") Dropped = true;
            W.previous_.clear();
        }
        if (identity(Object["source"]) && Object["source"] != W.id_) W.source_ = Object["source"].toString();
        else if (Object.contains("source") && Object["source"] != "") Dropped = true;
        S.windows_.append(std::move(W));
    }
    if (Dropped) Loaded.dropped_.append("windows");
    if (const auto* Main = primary(S)) {
        S.current_ = Main->current_;
        S.previous_ = Main->previous_;
        S.geometry_ = Main->geometry_;
    } else {
        S.implicitWindow_ = WindowState{uuid(), S.current_, S.previous_, S.geometry_, true};
        S.windows_.append(*S.implicitWindow_);
    }
}

void readClosed(const QJsonValue& Value, LoadedSession& Loaded) {
    if (Value.isUndefined()) return;
    auto& Closed = Loaded.state_.closed_;
    bool Dropped = !Value.isArray();
    for (const auto& Item : Value.toArray()) {
        if (Closed.size() == 20) {
            Dropped = true;
            break;
        }
        const auto Object = Item.toObject();
        ClosedWorkspace Entry;
        Entry.closedAt_ = QDateTime::fromString(Object["closedAt"].toString(), Qt::ISODateWithMs);
        if (!Entry.closedAt_.isValid() || Entry.closedAt_.timeSpec() != Qt::UTC ||
            !readPlace(Object, Entry.geometry_, Entry.position_)) {
            Dropped = true;
            continue;
        }
        // 닫은 사본의 id는 다시 열 때만 현재 목록과 대조한다.
        QSet<QString> Ids;
        auto W = readWorkspace(Object["workspace"].toObject(), Ids, Loaded.dropped_);
        if (!W) {
            Dropped = true;
            continue;
        }
        Entry.workspace_ = std::move(*W);
        Closed.append(std::move(Entry));
    }
    if (Dropped) Loaded.dropped_.append("closed");
}

PanelLayout oldLayout(const QByteArray& Bytes, const QStringList& Panels) {
    auto Layout = PanelLayout::Make(PanelLayout::Preset::SideBySide, Panels);
    // QSplitter::saveState의 머리와 두 크기만 읽는다. 저장된 개수로 메모리를 할당하지 않는다.
    QDataStream Stream(Bytes);
    Stream.setVersion(QDataStream::Qt_5_0);
    qint32 Magic = 0, Version = 0, Count = 0, Left = 0, Right = 0;
    Stream >> Magic >> Version >> Count >> Left >> Right;
    if (Stream.status() != QDataStream::Ok || Magic != 0xff || (Version != 0 && Version != 1) ||
        Count != 2 || Left <= 0 || Right <= 0) return Layout;
    auto Saved = Layout.Encode();
    Saved["ratio"] = QJsonArray{Left, Right};
    return PanelLayout::Decode(Saved, Panels).value_or(Layout);
}

Session upgrade(const State& Old) {
    Workspace W;
    W.id_ = uuid();
    W.name_ = QCoreApplication::translate("Workspace", "파일 관리");
    W.icon_ = "folder";
    // 자리를 바꿨거나 나눴다가 닫은 패널은 처음과 다른 열 설정을 쓴다. 이 형식부터는 패널마다 적는다.
    QStringList Keys;
    for (const auto& Value : Old.solo_["columnKeys"].toArray())
        if (identity(Value) && !Keys.contains(Value.toString())) Keys.append(Value.toString());
    if (Keys.size() != 2) Keys = {"cmpLeftPanel", "cmpRightPanel"};
    W.panels_ = {{uuid(), {}, Keys[0], Old.left_.tabs_, Old.left_.active_},
                 {uuid(), {}, Keys[1], Old.right_.tabs_, Old.right_.active_}};
    W.layout_ = oldLayout(Old.layout_, {W.panels_[0].id_, W.panels_[1].id_});
    W.activePanel_ = W.panels_[Old.activePane_].id_;
    W.solo_ = Old.solo_;
    W.solo_.remove("columnKeys");
    return {W.id_, {}, {W}, Old.geometry_, Old.defaults_, Old.commandHistory_};
}

QByteArray current(const hc::settings::JsonStore& Store) {
    const auto Value = Store.Object().value("workspace");
    return Value.isUndefined() ? QByteArray{} : Value.toJson(QJsonValue::JsonFormat::Compact);
}

bool backup(const QString& FileName, LoadedSession& Loaded) {
    if ((!Loaded.migrated_ && !Loaded.damaged_) || Loaded.backupFor_ == FileName) return true;
    const auto Dir = QFileInfo(FileName).absoluteDir();
    auto Name = Dir.filePath(Loaded.migrated_ ? "workspace.v2.json" : "workspace.damaged.json");
    QLockFile Lock(Name + ".lock");
    if (!Lock.tryLock(0)) return false;
    if (QFileInfo::exists(Name) && !QFileInfo(Name).isFile()) return false;
    if (Loaded.damaged_ && QFileInfo::exists(Name)) {
        // 앞서 남긴 다른 손상 사본을 덮지 않는다. 같은 손상의 재시작은 중복 보관하지 않는다.
        const auto Suffix = QCryptographicHash::hash(Loaded.original_, QCryptographicHash::Sha256).toHex();
        QFile Earlier(Name);
        if (!Earlier.open(QIODevice::ReadOnly) || Earlier.read(Limit + 1) != Loaded.original_)
            Name = Dir.filePath("workspace.damaged." + QString::fromLatin1(Suffix) + ".json");
    }
    if (!QFileInfo::exists(Name)) {
        QSaveFile File(Name);
        if (!File.open(QIODevice::WriteOnly) || File.write(Loaded.original_) != Loaded.original_.size() || !File.commit()) return false;
    }
    Loaded.backupFor_ = FileName;
    return true;
}
}

void SetTerminal(TabState& Tab, const Terminal& Value) {
    Tab.view_[TerminalKey] = QJsonObject{{"connection", Value.connection_}, {"folder", Value.folder_}, {"profile", Value.profile_}};
}
std::optional<Terminal> TerminalOf(const TabState& Tab) { return terminal(Tab.view_[TerminalKey].toObject()); }
void SetDetail(TabState& Tab, const QJsonObject& Value) {
    if (Value.isEmpty()) Tab.view_.remove(DetailKey);
    else Tab.view_[DetailKey] = Value;
}
QJsonObject DetailOf(const TabState& Tab) { return Tab.view_[DetailKey].toObject(); }
void SetViewerSession(TabState& Tab, const QString& Value) {
    if (Value.isEmpty()) Tab.view_.remove(ViewerKey);
    else Tab.view_[ViewerKey] = Value;
}
QString ViewerSessionOf(const TabState& Tab) { return Tab.view_[ViewerKey].toString(); }
bool HoldsDocument(const TabState& Tab) {
    const bool Kept = !ViewerSessionOf(Tab).isEmpty();
    return Tab.provider_ == "hc.document" ? Tab.view_.value("hc.document.dirty").toBool(Kept) : Kept || DetailOf(Tab)["type"] == "document";
}
namespace {
// 문서 · 터미널 · 도구가 아닌, 폴더를 보이는 탭.
bool isFolder(const TabState& Tab) { return Tab.provider_ != "hc.document" && !Tab.view_.contains(TerminalKey) && !Tab.view_.contains("system"); }
}

Session DefaultSession() {
    State Base;
    for (auto* Pane : {&Base.left_, &Base.right_}) {
        TabState Tab;
        Tab.id_ = uuid();
        Tab.location_ = {storage::LocatorKind::Shell, "::{20D04FE0-3AEA-1069-A2D8-08002B30309D}"};
        Pane->tabs_.append(Tab);
    }
    return upgrade(Base);
}

QByteArray EncodeSession(const Session& Value, const QJsonArray& Skipped) {
    QJsonArray Array;
    for (const auto& W : Value.workspaces_) Array.append(encodeWorkspace(W));
    for (const auto& Bad : Skipped) Array.append(Bad);
    const auto* Main = primary(Value);
    const auto& Geometry = Main ? Main->geometry_ : Value.geometry_;
    QJsonObject Root{{"version", 3}, {"current", Main ? Main->current_ : Value.current_},
                     {"previous", Main ? Main->previous_ : Value.previous_}, {"workspaces", Array},
                     {"geometry", QString::fromLatin1(Geometry.toBase64())}, {"defaults", Value.defaults_},
                     {"commandHistory", QJsonArray::fromStringList(Value.commandHistory_)}};
    // 처음 창 하나의 값은 이미 최상위에 있다. 예전 형식 3과 바이트까지 같게 둔다.
    if (Main && (Value.windows_.size() > 1 || !Main->first_ || !Main->source_.isEmpty() ||
                 Main->position_.frame_.isValid() || !Value.closed_.isEmpty())) {
        QJsonArray Windows;
        for (const auto& W : Value.windows_) {
            auto Object = encodePlace(W.geometry_, W.position_);
            Object["id"] = W.id_;
            Object["current"] = W.current_;
            Object["previous"] = W.previous_;
            Object["first"] = W.first_;
            if (W.minimized_) Object["minimized"] = true;
            Object["source"] = W.source_;
            Windows.append(Object);
        }
        Root["windows"] = Windows;
    }
    if (!Value.closed_.isEmpty()) {
        QJsonArray Closed;
        for (const auto& Entry : Value.closed_) {
            auto Object = encodePlace(Entry.geometry_, Entry.position_);
            Object["closedAt"] = Entry.closedAt_.toUTC().toString(Qt::ISODateWithMs);
            Object["workspace"] = encodeWorkspace(Entry.workspace_);
            Closed.append(Object);
        }
        Root["closed"] = Closed;
    }
    return QJsonDocument(Root).toJson(QJsonDocument::Compact);
}

Workspace AtStartup(Workspace Saved) {
    if (Saved.startup_ == Startup::Fixed) {
        auto Whole = Saved;
        QHash<QString, TabState> Last;
        for (const auto& P : std::as_const(Saved.panels_)) for (const auto& Tab : P.tabs_) Last.insert(Tab.id_, Tab);
        QSet<QString> Fixed, Settled;
        for (const auto& P : std::as_const(Saved.panels_))
            for (const auto& Each : std::as_const(Saved.fixed_)) if (Each.id_ == P.id_) for (const auto& Tab : Each.tabs_) Fixed.insert(Tab.id_);
        for (auto& P : Saved.panels_)
            for (const auto& Each : std::as_const(Saved.fixed_)) {
                if (Each.id_ != P.id_) continue;
                // 고치던 문서 탭은 정한 탭이 아니어도 남긴다. 빼면 보관한 내용을 열 곳이 없다.
                auto Papers = P.tabs_;
                Papers.removeIf([&](const TabState& Tab) { return Tab.provider_ != "hc.document" || !HoldsDocument(Tab) || Fixed.contains(Tab.id_); });
                P.tabs_ = Each.tabs_;
                P.active_ = Each.active_;
                Settled.insert(P.id_);
                for (auto& Tab : P.tabs_) {
                    const auto Now = Last.value(Tab.id_);
                    const auto Detail = DetailOf(Now);
                    // 폴더 탭에서 연 도구의 고치던 값은 그 도구가 있어야 열 수 있다.
                    if (Detail["edited"].toBool()) Tab = Now;
                    else if (Tab.provider_ == "hc.document") {
                        // 정할 때 적힌 보관본은 이미 없을 수 있다. 그 뒤 다른 이름으로 저장하고 고쳤으면 보관본은 새 파일의 것이다.
                        const bool Held = Now.provider_ == Tab.provider_ && HoldsDocument(Now);
                        if (Held) Tab.location_ = Now.location_;
                        SetViewerSession(Tab, Held ? ViewerSessionOf(Now) : QString{});
                        Tab.view_["hc.document.dirty"] = Held;
                    }
                    else SetDetail(Tab, std::as_const(Tab.view_)["system"].toObject()["kind"].toString() == Now.view_["system"].toObject()["kind"].toString() ? Detail : QJsonObject{});
                }
                // 자리가 모자라면 다시 열 수 있는 정한 탭을 뒤에서부터 뺀다. 고치던 탭은 정한 것이라도 남긴다.
                const auto Front = P.tabs_.value(P.active_).id_;
                for (auto At = P.tabs_.size(); At-- > 0 && P.tabs_.size() + Papers.size() > TabLimit;)
                    if (!HoldsDocument(P.tabs_[At]) && !DetailOf(P.tabs_[At])["edited"].toBool()) P.tabs_.removeAt(At);
                // 고치던 것만으로도 넘치면 정한 탭으로 모으지 않고 마지막 배치를 연다. 자리를 넘은 패널은 열 때 통째로 거절된다.
                if (P.tabs_.size() + Papers.size() > TabLimit) {
                    Whole.startup_ = Startup::Last;
                    Whole = AtStartup(std::move(Whole));
                    Whole.startup_ = Startup::Fixed;
                    return Whole;
                }
                P.tabs_ += Papers;
                const auto Seen = std::ranges::find(P.tabs_, Front, &TabState::id_);
                P.active_ = Seen == P.tabs_.end() ? qMin(P.active_, int(P.tabs_.size()) - 1) : int(Seen - P.tabs_.begin());
            }
        // 그 뒤에 더한 패널은 마지막 탭을 연다. 그리로 옮긴 정한 탭은 원래 패널에 돌아와 있으므로 뺀다. 같은 id 가 둘이면 저장할 수 없다.
        for (auto& P : Saved.panels_) {
            if (Settled.contains(P.id_)) continue;
            const auto Front = P.tabs_.value(P.active_).id_;
            auto Rest = P.tabs_;
            Rest.removeIf([&](const TabState& Tab) { return Fixed.contains(Tab.id_); });
            // 패널은 비울 수 없다. 폴더 탭은 같은 곳을 새 탭으로 연다.
            // 문서는 두 곳에서 열 수 없고, 터미널은 연결을 하나 더 만들며, 도구는 원래 패널로 돌아갔다. 그런 탭뿐이면 홈 폴더를 연다.
            if (Rest.isEmpty()) {
                Rest = P.tabs_;
                Rest.removeIf([](const TabState& Tab) { return !isFolder(Tab); });
                if (Rest.isEmpty()) {
                    TabState Home;
                    Home.location_ = {storage::LocatorKind::Local, QDir::toNativeSeparators(QDir::homePath()).toStdString()};
                    Rest.append(Home);
                }
                for (auto& Tab : Rest) {
                    Tab.id_ = uuid();
                    SetDetail(Tab, {});
                    SetViewerSession(Tab, {});
                }
            }
            P.tabs_ = std::move(Rest);
            const auto At = std::ranges::find(P.tabs_, Front, &TabState::id_);
            P.active_ = At == P.tabs_.end() ? 0 : int(At - P.tabs_.begin());
        }
    }
    // 상세가 덮던 탭이 돌아오지 않으면 그 패널의 지금 탭에 연다.
    QSet<QString> Tabs;
    for (const auto& P : std::as_const(Saved.panels_)) for (const auto& Tab : P.tabs_) Tabs.insert(Tab.id_);
    for (auto& P : Saved.panels_)
        for (auto& Tab : P.tabs_) {
            auto Detail = DetailOf(Tab);
            if (Detail.isEmpty() || Tabs.contains(Detail["at"].toString())) continue;
            Detail.remove("at");
            SetDetail(Tab, Detail);
        }
    return Saved;
}
LoadedSession DecodeSession(const QByteArray& Bytes) {
    LoadedSession Result;
    Result.original_ = Bytes;
    Result.exists_ = true;
    const auto Fail = [&](const QString& Error, bool Recover = false) {
        Result.state_ = DefaultSession();
        Result.writable_ = Result.damaged_ = Recover;
        Result.error_ = Error;
        return Result;
    };
    if (Bytes.size() > Limit) return Fail("workspace-size-limit");
    auto Root = QJsonDocument::fromJson(Bytes).object();
    if (!Root.contains("version")) return Fail("workspace-invalid-json", true);
    const int Version = Root["version"].toInt();
    if (Version == 1 || Version == 2) {
        auto Old = Decode(Bytes);
        if (Old.error_ == "workspace-invalid-layout" && Root.contains("layout")) {
            Root.remove("layout");
            Old = Decode(QJsonDocument(Root).toJson(QJsonDocument::Compact));
        }
        if (!Old.writable_) return Fail(Old.error_, true);
        Result.state_ = upgrade(Old.state_);
        Result.migrated_ = true;
        return Result;
    }
    if (Version != 3) return Fail("workspace-unsupported-version");
    const auto Array = Root["workspaces"].toArray();
    if (Array.size() > WorkspaceLimit) return Fail("workspace-count-limit");
    auto& S = Result.state_;
    QSet<QString> Seen, Workspaces;
    for (const auto& Item : Array) {
        // 실패한 조각이 차지하던 id는 다음 워크스페이스에서 다시 쓸 수 있어야 한다.
        auto Next = Seen;
        auto W = readWorkspace(Item.toObject(), Next, Result.dropped_);
        if (!W) {
            Result.skipped_.append(Item);
            continue;
        }
        Seen = std::move(Next);
        Workspaces.insert(W->id_);
        S.workspaces_.append(std::move(*W));
    }
    if (S.workspaces_.isEmpty()) return Fail("workspace-no-valid-workspace", true);
    S.current_ = Root.value("current").toString();
    if (!Workspaces.contains(S.current_)) {
        if (Root.contains("current")) Result.dropped_.append("current");
        S.current_ = S.workspaces_.first().id_;
    }
    S.previous_ = Root["previous"].toString();
    if (!Workspaces.contains(S.previous_)) S.previous_.clear();
    // 공통 보기 값이 잘못돼도 읽어 둔 탭을 버리거나 이후 저장을 막지 않는다.
    if (!readGeometry(Root.value("geometry"), S.geometry_)) Result.dropped_.append("geometry");
    const auto Defaults = Root.value("defaults");
    if (!Defaults.isUndefined() && !Defaults.isObject()) Result.dropped_.append("defaults");
    else S.defaults_ = Defaults.toObject();
    const auto Commands = Root.value("commandHistory");
    if (!Commands.isUndefined()) {
        const auto History = Commands.toArray();
        if (!Commands.isArray() || History.size() > 100 ||
            std::ranges::any_of(History, [](const QJsonValue& Entry) { return !text(Entry, 32768); }))
            Result.dropped_.append("commandHistory");
        else
            for (const auto& Entry : History) S.commandHistory_.append(Entry.toString());
    }
    readWindows(Root.value("windows"), Result, Workspaces);
    readClosed(Root.value("closed"), Result);
    return Result;
}

LoadedSession LoadSession(hc::settings::JsonStore& Store) {
    LoadedSession Result;
    if (!Store.Writable() || !Store.Object().contains("workspace")) {
        Result.state_ = DefaultSession();
        Result.writable_ = Store.Writable();
        Result.error_ = Store.Error();
        return Result;
    }
    Result = DecodeSession(current(Store));
    if (!backup(Store.FileName(), Result)) {
        Result.error_ = "workspace-backup-failed";
        Result.writable_ = false;
    }
    return Result;
}

bool SaveSession(hc::settings::JsonStore& Store, LoadedSession& Previous, const Session& Value) {
    if (!Previous.writable_) return false;
    const auto Fail = [&](const QString& Error) { Previous.error_ = Error; return false; };
    const auto Current = current(Store);
    if (Current != Previous.original_ && (Previous.pending_.isEmpty() || Current != Previous.pending_))
        return Fail("workspace-changed-in-another-window");
    const auto Skipped = Previous.damaged_ ? QJsonArray{} : Previous.skipped_;
    if (Value.workspaces_.isEmpty() || Value.workspaces_.size() + Skipped.size() > WorkspaceLimit)
        return Fail("workspace-invalid-state");
    const auto Bytes = EncodeSession(Value, Skipped);
    auto Checked = DecodeSession(Bytes);
    const auto* Main = primary(Value);
    if (!Checked.writable_ || Checked.damaged_ || !Checked.dropped_.isEmpty() || Checked.skipped_ != Skipped ||
        Checked.state_.workspaces_.size() != Value.workspaces_.size() ||
        Checked.state_.current_ != (Main ? Main->current_ : Value.current_) ||
        Checked.state_.previous_ != (Main ? Main->previous_ : Value.previous_)) return Fail("workspace-invalid-state");
    if (!backup(Store.FileName(), Previous)) return Fail("workspace-backup-failed");
    auto Next = Store.Object();
    Next["workspace"] = hc::settings::JsonObject(Bytes);
    if (!Store.Replace(Next)) {
        Previous.pending_ = Bytes;
        const auto Error = Store.Error();
        return Fail(Error.endsWith(": changed-on-disk") || Error.contains(": conflict: workspace") ?
                    QStringLiteral("workspace-changed-in-another-window") : Error);
    }
    Previous = std::move(Checked);
    return true;
}
}
