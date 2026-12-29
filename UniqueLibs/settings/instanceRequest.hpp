#pragma once

/// 공통 라이브러리
#include "../../commonLibs/remote/path/location.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <functional>
#include <optional>
#include <utility>

namespace hc::settings {
// 시작할 때와 실행 중인 창에 넘길 때 같은 해석을 쓴다. 소켓과 무관한 값과 규칙이다.
struct InstanceRequest {
    enum class Action { Open, Workspace, NewWindow, Quit };
    struct Request {
        QJsonArray paths_;
        bool show_ = true;
        Action action_ = Action::Open;
        QString workspace_;
        bool operator==(const Request&) const = default;
        bool ShouldRun() const { return action_ != Action::Quit; }

        Request Forwarded(bool ShiftClick) const {
            auto Next = *this;
            if (ShiftClick && action_ == Action::Open && paths_.isEmpty() && show_) Next.action_ = Action::NewWindow;
            return Next;
        }

        // 첫 실행이면 복원할 창을 고를 때 먼저 적용한다. 지워진 바로 가기는 기본 동작으로 돌아간다.
        QString InitialWorkspace(const QStringList& Available, const QString& Default) const {
            return action_ == Action::Workspace && Available.contains(workspace_) ? workspace_ : Default;
        }
    };
    using Receiver = std::function<bool(const Request&)>;
    // Keep canonical server paths intact in both startup and forwarded requests.
    static bool ServerPath(const QString& Path) {
        if (Path.startsWith("git://")) return true; // 패널에서 전체 주소와 커밋을 검증한다.
        if (!Path.startsWith("sftp://") && !Path.startsWith("hc://")) return false;
        const auto At = remote::Parse(Path);
        return At && At->nesting_.empty() && remote::Uri(*At) == Path;
    }
    static QJsonArray Paths(const QStringList& Arguments) {
        QJsonArray Paths; QString Side = "active";
        for (int Index = 1; Index < Arguments.size() && Paths.size() < 64; ++Index) {
            auto Arg = Arguments[Index];
            if (Arg == "--config-dir") { ++Index; continue; }
            if (Arg == "--portable" || Arg.startsWith("--config-dir=")) continue;
            if (Arg == "--left" || Arg == "--right") {
                Side = Arg.mid(2); if (++Index >= Arguments.size()) break; Arg = Arguments[Index];
            } else if (Arg.startsWith("--left=") || Arg.startsWith("--right=")) {
                const int At = Arg.indexOf('='); Side = Arg.mid(2, At - 2); Arg = Arg.mid(At + 1);
            } else if (Arg.startsWith('-')) continue;
            if (Arg.isEmpty()) continue;
            Paths.append(QJsonObject{{"side", Side}, {"path", ServerPath(Arg) ? Arg : QDir::cleanPath(QFileInfo(Arg).absoluteFilePath())}});
            Side = "active";
        }
        return Paths;
    }
    static bool ValidWorkspace(const QString& Id) {
        return !Id.trimmed().isEmpty() && Id.size() <= 128 && !Id.contains(QChar::Null);
    }
    static std::optional<Request> Parse(const QStringList& Arguments, bool Show = true) {
        Request Value{Paths(Arguments), Show};
        for (int Index = 1; Index < Arguments.size(); ++Index) {
            const auto& Arg = Arguments[Index];
            // Paths가 바로 다음 인자를 값으로 소비하면 동작으로도 해석하지 않는다.
            if (Arg == "--config-dir" || Arg == "--left" || Arg == "--right") { ++Index; continue; }
            if (Arg == "--") break;
            Action Kind;
            if (Arg.startsWith("--workspace=")) {
                Kind = Action::Workspace;
                Value.workspace_ = Arg.mid(12);
                if (!ValidWorkspace(Value.workspace_)) return {};
            } else if (Arg == "--new-window") Kind = Action::NewWindow;
            else if (Arg == "--quit") Kind = Action::Quit;
            else if (Arg == "--workspace" || Arg.startsWith("--new-window=") || Arg.startsWith("--quit=")) return {};
            else continue;
            if (Value.action_ != Action::Open || (Kind == Action::Quit && !Value.paths_.isEmpty())) return {};
            Value.action_ = Kind;
            Value.show_ = Kind != Action::Quit;
        }
        return Value;
    }
    static bool ShiftNewWindow(const QStringList& Arguments, bool ShiftDown, bool FromTaskbar) {
        return ShiftDown && FromTaskbar && Arguments.size() == 1;
    }
    static QJsonObject Encode(const Request& Value) {
        QJsonObject Object{{"version", 1}, {"paths", Value.paths_}, {"show", Value.show_}};
        switch (Value.action_) {
        case Action::Open: break;
        case Action::Workspace: Object["action"] = "workspace"; Object["workspace"] = Value.workspace_; break;
        case Action::NewWindow: Object["action"] = "new-window"; break;
        case Action::Quit: Object["action"] = "quit"; break;
        }
        return Object;
    }
    static std::optional<Request> Decode(const QJsonObject& Object) {
        if (Object["version"] != QJsonValue(1) || !Object["paths"].isArray() || Object["paths"].toArray().size() > 64) return {};
        Request Value{Object["paths"].toArray(), Object["show"].toBool(true)};
        for (const auto& Each : std::as_const(Value.paths_)) {
            const auto Path = Each.toObject();
            if (!Path["path"].isString() || (!QDir::isAbsolutePath(Path["path"].toString()) && !ServerPath(Path["path"].toString()))
                || !QStringList{"active", "left", "right"}.contains(Path["side"].toString())) return {};
        }
        const auto Kind = Object["action"];
        if (Kind == "workspace") {
            Value.action_ = Action::Workspace;
            Value.workspace_ = Object["workspace"].toString();
            if (!ValidWorkspace(Value.workspace_)) return {};
        } else {
            if (Object.contains("workspace")) return {};
            if (Kind == "new-window") Value.action_ = Action::NewWindow;
            else if (Kind == "quit" && Value.paths_.isEmpty()) Value.action_ = Action::Quit;
            else if (!Kind.isUndefined()) return {};
        }
        if (Value.action_ != Action::Open) Value.show_ = Value.action_ != Action::Quit;
        return Value;
    }
    static bool Receive(const QJsonObject& Object, const Receiver& Deliver) {
        const auto Value = Decode(Object);
        if (!Value) return false;
        if (Value->action_ == Action::Open && !Value->show_ && Value->paths_.isEmpty()) return true;
        return Deliver && Deliver(*Value);
    }
    static bool Receive(const QJsonObject& Object, const std::function<bool(const QJsonArray&)>& Deliver) {
        return Receive(Object, [&](const Request& Value) {
            return Value.action_ == Action::Open && Deliver && Deliver(Value.paths_);
        });
    }
};
}
