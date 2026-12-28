#pragma once

/// UIs
#include "cmpView.hpp"

/// 고유 라이브러리
#include "UniqueLibs/remote/panelLocation.hpp"

namespace fm::ui { class StatusBand; }
namespace hc::terminal { class CTerminalView; }
namespace hc::remote { class Client; class ShellSession; }
namespace hc::workspace { struct TabState; struct Terminal; }

// 서버(sftp://)나 다른 PC(hc://)의 셸 하나를 보이는 탭 페이지. 셸이 끝나도 출력은 남기고, 새 셸은 같은 탭에서 연다.
class CTerminalPage final : public CViewT
{
    Q_OBJECT

public:
    enum class State { Opening, Open, Ended, Lost, Failed };

    CTerminalPage(std::shared_ptr<hc::remote::Client> Client, hc::remote::Location At, QJsonObject Profile, QWidget* Parent = nullptr);
    ~CTerminalPage() override;

    // 붙인 이름은 다른 탭과 같은 TabState::name_에 둔다. 셸이 출력한 제목은 쓰지 않는다.
    hc::workspace::Terminal         CaptureTerminal() const;
    void                            Capture( hc::workspace::TabState& Tab, const QString& Label ) const;
    static CTerminalPage*           Restore( const hc::workspace::TabState& Tab, QWidget* Parent = nullptr );

    QString                         Key() const { return hc::remote::panel::Id(at_); }
    bool                            Peer() const { return peer_; }
    State                           CurrentState() const { return state_; }
    // 셸이 실행 중이거나 여는 중이다. 되살려 놓고 아직 보지 않은 탭은 셸이 없다.
    bool                            Running() const { return !firstShow_ && ( state_ == State::Open || state_ == State::Opening ); }
    // 지금 이 셸의 신호를 받는 패널(CmpPanel::bindTerminal).
    QPointer<QObject>               listener_;
    // 셸이 알린 지금 폴더. 알리지 않는 셸이면 시작한 폴더다.
    hc::remote::Location            Folder() const;
    // 셸이 지금 Where 폴더에 있는 것이 확실한지. 폴더를 알리지 않는 셸은 사용자가 입력한 뒤로는 알 수 없다.
    bool                            StaysIn(const hc::remote::Location& Where) const;
    QString                         Header() const;
    QString                         StatusLeft() const;
    QString                         StatusRight() const;
    QString                         Prompt() const;
    QString                         Name() const { return name_; }

    // 명령 줄에서 받은 한 줄을 실행한다. 여는 중이면 준비된 뒤 보낸다. 끝난 셸이면 false.
    bool                            Run(const QString& Command);
    // 파일 패널의 명령은 그 폴더에서만 뜻이 맞다. 설정과 상관없이 폴더로 옮긴다. 옮길 수 없는 이름이면 false.
    bool                            RequireFolder();
    void                            Start();
    void                            Copy();
    void                            Paste();
    void                            Find();
    void                            Clear();
    bool                            HasInputFocus() const;

    void                            EnsureKeyboardFocusOnView() const override;
    void                            CloseView() override;

signals:
    void                            changed();
    void                            closeRequested();
    void                            panelRequested();
    void                            nextTabRequested();

private:
    void                            showEvent( QShowEvent* Event ) override;
    void                            reconnect( bool Interactive );
    void                            createView();
    void                            ready();
    void                            finish(State Next, const QString& Code, std::optional<int> ExitCode);
    void                            askClipboard(const QString& Text);
    std::optional<hc::remote::Location> reported() const;
    QByteArray                      enterFolder() const;

    std::shared_ptr<hc::remote::Client> client_;
    hc::remote::Location            at_;
    QJsonObject                     profile_;
    QString                         name_, user_, host_, title_, endedAt_;
    bool                            peer_ = false;
    bool                            restored_ = false, firstShow_ = false, connecting_ = false;
    State                           state_ = State::Opening;
    int                             history_ = 0, limit_ = 10000;
    bool                            prompted_ = false, moved_ = false, required_ = false;
    QStringList                     waiting_;
    QTimer                          quiet_;
    QPointer<hc::terminal::CTerminalView> view_;
    hc::remote::ShellSession*       shell_ = nullptr;
    fm::ui::StatusBand*             band_ = nullptr;
};
