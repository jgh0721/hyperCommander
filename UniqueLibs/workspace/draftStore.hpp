#pragma once

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QString>

#include <optional>

namespace hc::workspace {
// 시스템 도구에서 고치던 값. 비밀번호나 토큰이 들어 있을 수 있으므로 HyperCommander.json 에는 넣지 않고
// 설정 폴더의 recovery\workspace-drafts.dat 하나에 DPAPI 로 암호화해 둔다. 암호화하지 못하면 쓰지 않는다.
// GUI 스레드에서만 쓴다. 파일 쓰기는 Flush 에서 한 번에 하고, 부르는 쪽이 입력을 멈춘 뒤 부른다.
struct DraftKey {
    QString workspace_, tab_, kind_;   // kind_: registry, environment, tag …
    bool    operator==(const DraftKey&) const = default;
};
struct Draft {
    DraftKey    key_;
    QString     title_;                // 화면에 보일 이름(값 이름 등). 값 자체는 넣지 않는다
    QJsonObject body_;                 // 고치기 시작할 때의 값과 고치던 값, 캐럿. 도구가 정한다
    QDateTime   touched_;              // 마지막으로 고치거나 연 때(UTC)
    // 고치던 값이 같으면 같은 글. 캐럿만 옮긴 것은 고친 것으로 보지 않는다. 버리겠다는 답이 어느 값의 것인지 가릴 때 쓴다.
    QString     Fingerprint() const;
};
class DraftStore {
public:
    enum class State { Ready, Missing, OtherAccount, Damaged, EncryptFailed, WriteFailed };
    // Days: 0 보관 안 함, -1 무제한.
    explicit DraftStore(QString File, int Days);
    State                 Load();
    State                 Status() const { return state_; }
    // 읽지 못한 파일에 든 개수. 개수만 평문 머리에 둔다. 알 수 없으면 -1.
    int                   Unreadable() const { return unreadable_; }
    bool                  Enabled() const { return days_ != 0; }
    void                  SetDays(int Days);
    // 한도를 넘으면 같은 열쇠의 이전 값도 빼고 false를 돌려준다. 종료 때 따로 확인할 값이다.
    bool                  Put(Draft Value);
    std::optional<Draft>  Get(const DraftKey& Key) const;
    // 연 것도 쓴 것으로 친다.
    void                  Touch(const DraftKey& Key);
    void                  Remove(const DraftKey& Key);
    void                  RemoveTab(const QString& Tab);
    void                  RemoveWorkspace(const QString& Workspace);
    // 탭을 다른 워크스페이스로 옮겼을 때.
    void                  MoveTab(const QString& Tab, const QString& Workspace);
    int                   Count(const QString& Workspace = {}) const;
    QList<Draft>          All() const;
    // 기간이 지난 것을 지우고 지운 것을 돌려준다(body_ 는 비운다). Open 에 든 탭은 지우지 않는다.
    QList<Draft>          Expire(const QDateTime& Now, const QStringList& Open);
    void                  Clear();
    // 바뀐 것이 있으면 쓴다. 실패하면 false 이고 Status() 가 이유를 말한다. 이전 파일은 남는다.
    bool                  Flush();
private:
    struct Stored : Draft { qsizetype bytes_; };
    QByteArray              encrypted() const;
    QString                 file_;
    int                     days_ = 30, unreadable_ = 0;
    State                   state_ = State::Missing;
    bool                    changed_ = false;
    QList<Stored>           items_;
};
}
