#pragma once

/// 고유 라이브러리
#include "layoutTree.hpp"
#include "windowPlace.hpp"
#include "UniqueLibs/qtWorkspaceState.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDateTime>
#include <QJsonArray>

namespace hc::workspace {
inline constexpr int WorkspaceLimit = 32;
enum class Startup { Last, Fixed };
struct Panel {
    QString id_, name_, columnKey_;
    QVector<TabState> tabs_;
    int active_ = 0;
};
struct Workspace {
    QString id_, name_, icon_;
    PanelLayout layout_;
    QVector<Panel> panels_;
    QString activePanel_, target_;
    QJsonObject solo_;
    Startup startup_ = Startup::Last;
    QVector<Panel> fixed_;
    QByteArray window_;
    WindowPosition position_;
};
struct WindowState {
    QString id_, current_, previous_;
    QByteArray geometry_;
    bool first_ = false;
    QString source_;
    WindowPosition position_;
    bool minimized_ = false;
    bool operator==(const WindowState&) const = default;
};
struct ClosedWorkspace {
    QDateTime closedAt_;
    Workspace workspace_;
    QByteArray geometry_;
    WindowPosition position_;
};
struct Session {
    QString current_, previous_;
    QVector<Workspace> workspaces_;
    QByteArray geometry_;
    QJsonObject defaults_;
    QStringList commandHistory_;
    // 최근에 쓴 창부터. 목록을 만들기 전에는 위 세 필드로 처음 창을 나타낸다.
    QVector<WindowState> windows_;
    QVector<ClosedWorkspace> closed_;
    // 형식 3의 예전 호출부는 읽어 온 Session의 최상위 세 값만 갱신한다.
    std::optional<WindowState> implicitWindow_;
};
struct LoadedSession {
    Session state_;
    QByteArray original_, pending_;
    bool exists_ = false, writable_ = true;
    QString error_;
    QJsonArray skipped_;
    bool migrated_ = false, damaged_ = false;
    QString backupFor_;
    QStringList dropped_;   // 형식 3에서 값만 버린 공통 필드의 이름
};

// 기존 탭과 탭 묶음도 이 값을 그대로 전달하도록 TabState::view_에 두고 형식 3에서 별도 필드로 쓴다.
// 붙인 이름은 모든 탭에서 name_을 쓴다. 편집 내용은 DraftStore에만 둔다.
struct Terminal {
    QString connection_, folder_, profile_;
    bool operator==(const Terminal&) const = default;
};
void SetTerminal(TabState& Tab, const Terminal& Value);
std::optional<Terminal> TerminalOf(const TabState& Tab);
void SetDetail(TabState& Tab, const QJsonObject& Value);
QJsonObject DetailOf(const TabState& Tab);
void SetViewerSession(TabState& Tab, const QString& Value);
QString ViewerSessionOf(const TabState& Tab);
// 화면을 열지 않고 저장한 값만으로, 저장하지 않은 문서를 품은 탭인지 본다. 문서 탭이 고쳤는지 적어 두지 않았으면 보관한 것이 있을 때 고친 것으로 본다.
bool HoldsDocument(const TabState& Tab);

// 켤 때 열 값. '정한 탭만' 여는 워크스페이스는 정한 탭으로 돌아가되, 저장하지 않은 것이 있는 탭은 마지막 모습을 지킨다.
Workspace AtStartup(Workspace Saved);

Session DefaultSession();
QByteArray EncodeSession(const Session& Value, const QJsonArray& Skipped = {});
LoadedSession DecodeSession(const QByteArray& Bytes);
LoadedSession LoadSession(hc::settings::JsonStore& Store);
bool SaveSession(hc::settings::JsonStore& Store, LoadedSession& Previous, const Session& Value);
}
