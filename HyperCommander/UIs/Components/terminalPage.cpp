#include "stdafx.h"
#include "terminalPage.hpp"

/// 고유 라이브러리
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/commandUiConfig.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "UniqueLibs/remote/linkFailure.hpp"
#include "UniqueLibs/remote/panelSessions.hpp"
#include "UniqueLibs/remote/peerCommands.hpp"
#include "UniqueLibs/remote/shellSession.hpp"
#include "UniqueLibs/terminal/terminalState.hpp"
#include "UniqueLibs/terminal/terminalView.hpp"

/// 외부 라이브러리
#include <fmwidgets/Button.h>
#include <fmwidgets/StatusBand.h>

namespace {
namespace RemotePanel = hc::remote::panel;

// 연결 설정이 내는 문자 집합 이름을 터미널이 쓰는 코드 페이지로 바꾼다. 네 바이트 글자를 쓰는 GB18030은 GBK로 읽는다.
unsigned CodePage(const QByteArray& Charset)
{
    static const QHash<QByteArray, unsigned> Pages{{"euc-kr", 949}, {"cp949", 949}, {"shift_jis", 932}, {"gb18030", 936}, {"iso-8859-1", 28591}};
    return Pages.value(Charset.toLower(), 65001);
}

QJsonObject ConnectionProfiles()
{
    return hc::settings::AppSettings().CommittedObject()["connections"].toObject();
}
}

CTerminalPage::CTerminalPage(std::shared_ptr<hc::remote::Client> Client, hc::remote::Location At, QJsonObject Profile, QWidget* Parent)
    : CViewT(Parent), client_(std::move(Client)), at_(std::move(At)), profile_(std::move(Profile))
{
    viewMode_ = VM_TERMINAL;
    setObjectName("hc.terminalPage");
    const auto To = RemotePanel::Describe(Key(), ConnectionProfiles());
    name_ = To.name_;
    peer_ = To.peer_;
    user_ = profile_["user"].toString();
    // 프롬프트에는 셸이 보이는 것처럼 도메인을 뺀 이름을 쓴다. 숫자 주소는 그대로 둔다.
    host_ = To.host_;
    if (QHostAddress(host_).isNull()) host_ = host_.section('.', 0, 0);
    limit_ = profile_["terminal"].toObject()["scrollback"].toInt(10000);

    auto* Rows = new QVBoxLayout(this);
    Rows->setContentsMargins(0, 0, 0, 0);
    Rows->setSpacing(0);
    band_ = new fm::ui::StatusBand(this);
    band_->setObjectName("hc.terminalBand");
    band_->setEdgeLines(Qt::TopEdge);
    band_->addAction("restart", tr("새 셸 시작"));
    band_->hide();
    Rows->addWidget(band_);
    connect(band_, &fm::ui::StatusBand::actionTriggered, this, [this] {
        if ( restored_ && ( state_ == State::Failed || state_ == State::Lost ) ) reconnect( true );
        else Start();
        EnsureKeyboardFocusOnView();
    });
    // 셸이 첫 화면을 다 쓴 뒤에 폴더를 옮긴다. 먼저 보내면 같은 줄이 두 번 보인다.
    quiet_.setSingleShot(true);
    connect(&quiet_, &QTimer::timeout, this, &CTerminalPage::ready);
}

CTerminalPage::~CTerminalPage()
{
    if (shell_) shell_->disconnect(this);
}

hc::workspace::Terminal CTerminalPage::CaptureTerminal() const
{
    return hc::terminal::CaptureTerminal( Folder(), name_ );
}

void CTerminalPage::Capture( hc::workspace::TabState& Tab, const QString& Label ) const
{
    Tab.name_ = Label;
    hc::workspace::SetTerminal( Tab, CaptureTerminal() );
}

CTerminalPage* CTerminalPage::Restore( const hc::workspace::TabState& Tab, QWidget* Parent )
{
    const auto Value = hc::workspace::TerminalOf( Tab );
    if ( !Value ) return nullptr;
    const auto Profile = RemotePanel::Profile( ConnectionProfiles(), Value->connection_ );
    const auto At = hc::terminal::RestoreFolder( *Value, Profile );
    if ( !At ) return nullptr;
    auto* Page = new CTerminalPage( {}, *At, Profile, Parent );
    Page->restored_ = Page->firstShow_ = Page->required_ = true;
    Page->peer_ = RemotePanel::IsPeer( *At );
    if ( Page->name_.isEmpty() ) Page->name_ = Value->profile_;
    Page->setWindowTitle( Tab.name_.isEmpty() ? Page->name_ : Tab.name_ );
    return Page;
}

void CTerminalPage::showEvent( QShowEvent* Event )
{
    CViewT::showEvent( Event );
    if ( std::exchange( firstShow_, false ) ) reconnect( false );
}

void CTerminalPage::reconnect( bool Interactive )
{
    if ( connecting_ || state_ == State::Open ) return;
    state_ = State::Opening;
    band_->hide();
    const auto Profiles = ConnectionProfiles();
    profile_ = RemotePanel::Profile( Profiles, Key() );
    const auto To = RemotePanel::Describe( Key(), Profiles );
    if ( To.name_.isEmpty() || To.peer_ != peer_ || ( !peer_ && profile_.isEmpty() ) ) {
        finish( State::Failed, "name.invalid", {} );
        return;
    }
    name_ = To.name_;
    limit_ = profile_["terminal"].toObject()["scrollback"].toInt( 10000 );
    auto& Sessions = RemotePanel::Sessions::Shared();
    const auto Directory = hc::settings::Paths().directory_;
    client_ = Sessions.Ensure( Directory );
    connecting_ = true;
    const auto Done = [this]( const hc::remote::Frame& Reply ) {
        connecting_ = false;
        if ( Reply.kind_ != hc::remote::Kind::Response ) {
            finish( State::Failed, Reply.Fields().value( 2 ).toString(), {} );
            return;
        }
        delete std::exchange( shell_, nullptr );
        Start();
        if ( isVisible() && isActiveWindow() && hasFocus() ) EnsureKeyboardFocusOnView();
    };
    if ( Interactive ) {
        Sessions.Open( this, this, Directory, Profiles, at_, Done );
        return;
    }
    // 복원만으로 로그인·지문 확인 창을 띄우지 않는다. 사용자가 다시 연결할 때 기존 질문 절차를 쓴다.
    const auto Call = client_->Submit( { peer_ ? "peer.status" : "open", Key() } );
    auto* Watcher = new QFutureWatcher<hc::remote::Frame>( this );
    Call.OnEvent( Watcher, [Client = client_, Call] {
        while ( const auto Event = Call.Take() ) {
            if ( Event->kind_ == hc::remote::Kind::Prompt ) Client->Cancel( Call.id_ );
        }
    } );
    connect( Watcher, &QObject::destroyed, [Client = client_, Call] {
        if ( !Call.result_.isFinished() ) Client->Cancel( Call.id_ );
    } );
    connect( Watcher, &QFutureWatcherBase::finished, this, [Watcher, Done] {
        Watcher->deleteLater();
        Done( Watcher->result() );
    } );
    Watcher->setFuture( Call.result_ );
}

void CTerminalPage::createView()
{
    if (view_) { layout()->removeWidget(view_); view_->disconnect(this); view_->deleteLater(); }
    const auto Settings = profile_["terminal"].toObject();
    const auto Charset = peer_ ? QByteArray("UTF-8") : RemotePanel::Charset(profile_);
    view_ = new hc::terminal::CTerminalView(this, limit_, CodePage(Charset));
    view_->setObjectName("hc.terminalView");
    view_->SetConfirmMultiline(Settings["confirmMultiline"].toBool(true));
    if (const auto Family = Settings["font"].toString("panel"); Family != "panel" && !Family.isEmpty()) {
        auto Font = view_->font();
        Font.setFamily(Family);
        view_->SetTerminalFont(Font);
    }
    const auto Policy = Settings["clipboardWrite"].toString("ask");
    view_->SetClipboardPolicy([this, Policy](const QString& Text) {
        if (Policy == "ask") QMetaObject::invokeMethod(this, [this, Text] { askClipboard(Text); }, Qt::QueuedConnection);
        return Policy == "allow";
    });
    // Ctrl·Alt 를 함께 누르는 단독 전환 키는 터미널에서도 창의 것이다. F11 은 셸 프로그램이 쓰므로 그대로 보낸다.
    view_->SetHostKeys([](const QKeySequence& Key) {
        const auto& Keys = TyStCommandMgr::GetInstance()->Retrieve();
        return hc::ui::WorkspaceHostKeys( Keys ).contains( Key )
            || ( Key[0].keyboardModifiers() != Qt::NoModifier && hc::ui::CommandKeys( Keys, "hc.panel.toggleSolo" ).contains( Key ) );
    });
    static_cast<QVBoxLayout*>(layout())->insertWidget(0, view_, 1);
    connect(view_, &hc::terminal::CTerminalView::HistoryChanged, this, [this](int Lines) { history_ = Lines; emit changed(); });
    connect(view_, &hc::terminal::CTerminalView::TitleChanged, this, [this](const QString& Title) { title_ = Title; emit changed(); });
    connect(view_, &hc::terminal::CTerminalView::GridChanged, this, &CTerminalPage::changed);
    connect(view_, &hc::terminal::CTerminalView::PanelRequested, this, &CTerminalPage::panelRequested);
    connect(view_, &hc::terminal::CTerminalView::NextTabRequested, this, &CTerminalPage::nextTabRequested);
    view_->installEventFilter(this);
    setFocusProxy(view_);
    view_->show();
}

void CTerminalPage::Start()
{
    if ( firstShow_ || connecting_ || !client_ ) return;
    if (state_ == State::Open || (shell_ && state_ == State::Opening)) return;
    delete std::exchange(shell_, nullptr);
    try {
        createView();
    } catch (const std::exception&) {
        // 설치 파일(Libs/ghostty-vt.dll)이 없거나 손상되었다. 이 탭만 멈춘다.
        state_ = State::Opening;
        finish(State::Failed, "shell.engine", {});
        return;
    }
    history_ = 0;
    title_.clear(); endedAt_.clear();
    prompted_ = moved_ = false;
    state_ = State::Opening;
    band_->hide();
    using hc::remote::ShellSession;
    shell_ = new ShellSession(client_, Key(), this);
    connect(shell_, &ShellSession::Opened, this, [this] {
        state_ = State::Open;
        quiet_.start(1500);
        emit changed();
    });
    connect(shell_, &ShellSession::Output, view_, &hc::terminal::CTerminalView::Feed);
    connect(shell_, &ShellSession::Output, this, [this] { if (!prompted_) quiet_.start(120); });
    connect(shell_, &ShellSession::Ended, this, [this](bool Lost, std::optional<int> Code) { finish(Lost ? State::Lost : State::Ended, {}, Code); });
    connect(shell_, &ShellSession::Failed, this, [this](const QString& Code) { finish(State::Failed, Code, {}); });
    connect(view_, &hc::terminal::CTerminalView::BytesReady, shell_, &ShellSession::Send);
    connect(view_, &hc::terminal::CTerminalView::BytesReady, this, [this](const QByteArray& Bytes) { moved_ |= Bytes.contains('\r') || Bytes.contains('\n'); });
    connect(view_, &hc::terminal::CTerminalView::BytesApplied, shell_, &ShellSession::Applied);
    connect(view_, &hc::terminal::CTerminalView::GridChanged, shell_, &ShellSession::Resize);
    // 다른 PC의 셸은 그 PC가 쓰는 경로(D:/폴더)로 시작한다. 드라이브 목록에서 열면 그 PC의 사용자 폴더다.
    shell_->Open(view_->Grid(), peer_ ? QDir::fromNativeSeparators(RemotePanel::FolderOnPc(at_)) : QString());
    emit changed();
}

QByteArray CTerminalPage::enterFolder() const
{
    if (peer_ || (!required_ && !profile_["terminal"].toObject()["panelCwd"].toBool(true))) return {};
    auto Folder = at_;
    Folder.nesting_.clear();
    Folder.kind_ = hc::storage::LocatorKind::Plugin;
    auto Raw = QByteArray::fromPercentEncoding(hc::remote::Uri(Folder).section('/', 3).toLatin1()).prepend('/');
    while (Raw.size() > 1 && Raw.endsWith('/')) Raw.chop(1);
    // 입력으로 보내는 글자다. 제어 문자는 셸이 명령으로 받아들일 수 있다.
    if (std::ranges::any_of(Raw, [](char C) { return uchar(C) < 0x20 || C == 0x7f; })) return {};
    static const QRegularExpression Drive("^/[A-Za-z]:(/|$)"), Plain("^[A-Za-z0-9_@%+=:,./-]+$");
    if (Drive.match(QString::fromLatin1(Raw)).hasMatch()) {
        // cmd 와 PowerShell 이 함께 이해하는 형태만 보낸다.
        if (Raw.contains('"') || Raw.contains('$') || Raw.contains('`') || Raw.contains('%')) return {};
        return "pushd \"" + Raw.mid(1).replace('/', '\\') + "\"\r";
    }
    if (Plain.match(QString::fromLatin1(Raw)).hasMatch()) return "cd " + Raw + '\r';
    return "cd '" + Raw.replace("'", "'\\''") + "'\r";
}

void CTerminalPage::ready()
{
    if (prompted_ || state_ != State::Open || !shell_) return;
    prompted_ = true;
    if (const auto Enter = enterFolder(); !Enter.isEmpty()) shell_->Send(Enter);
    else moved_ |= !peer_;
    if (const auto First = profile_["terminal"].toObject()["startCommand"].toString(); !First.isEmpty()) Run(First);
    for (const auto& Command : std::exchange(waiting_, {})) Run(Command);
}

bool CTerminalPage::Run(const QString& Command)
{
    if (state_ == State::Opening || (state_ == State::Open && !prompted_)) { waiting_.append(Command); return true; }
    if (state_ != State::Open || !shell_) return false;
    static const QRegularExpression Moves("\\b(cd|chdir|pushd|popd|sl|set-location|push-location|pop-location)\\b", QRegularExpression::CaseInsensitiveOption);
    moved_ |= Command.contains(Moves);
    QStringEncoder Encode(peer_ ? "UTF-8" : RemotePanel::Charset(profile_).constData());
    shell_->Send(QByteArray(Encode(Command)) + '\r');
    return true;
}

bool CTerminalPage::RequireFolder()
{
    required_ = true;
    return peer_ || !enterFolder().isEmpty();
}

void CTerminalPage::finish(State Next, const QString& Code, std::optional<int> ExitCode)
{
    if (state_ == State::Ended || state_ == State::Lost || state_ == State::Failed) return;
    state_ = Next;
    quiet_.stop();
    waiting_.clear();
    endedAt_ = QTime::currentTime().toString("HH:mm:ss");
    // 끝난 화면은 복사와 찾기에만 쓴다. 입력은 더 보내지 않는다.
    if (view_) QObject::disconnect(view_, nullptr, shell_, nullptr);
    if (Next == State::Ended && profile_["terminal"].toObject()["closeOnExit"].toBool()) {
        QMetaObject::invokeMethod(this, &CTerminalPage::closeRequested, Qt::QueuedConnection);
        return;
    }
    auto* Again = band_->action("restart");
    Again->setText(tr("새 셸 시작"));
    if ( restored_ && ( Next == State::Lost || ( Next == State::Failed && !Code.startsWith( "shell." ) ) ) ) {
        band_->setTone( fm::style::Token::Danger );
        band_->setText( tr( "연결 안 됨" ), Code == "name.invalid" ? tr( "저장한 연결을 찾을 수 없습니다." )
            : tr( "%1에 다시 연결하려면 로그인을 확인하세요." ).arg( name_ ) );
        Again->setText( tr( "다시 연결(&R)" ) );
    } else if (Next == State::Lost) {
        band_->setTone(fm::style::Token::Danger);
        band_->setText(tr("연결이 끊겨 셸이 끝났습니다"),
            tr("실행하던 프로그램도 %1에서 끝났을 수 있습니다. 위의 출력은 복사할 수 있습니다.").arg(peer_ ? name_ : tr("서버")));
    } else if (Next == State::Ended) {
        band_->setTone(fm::style::Token::Fg3);
        band_->setText(tr("셸이 끝났습니다"), ExitCode && *ExitCode ? tr("종료 코드 %1 · 위의 출력은 복사할 수 있습니다.").arg(*ExitCode)
            : tr("위의 출력은 복사할 수 있습니다."));
    } else {
        auto To = RemotePanel::Describe(Key(), ConnectionProfiles());
        auto Reason = RemotePanel::Explain(Code, To);
        if (Code == "shell.unavailable" || Code == "shell.refused") {
            Reason.title_ = tr("%1에서 터미널을 열 수 없습니다").arg(name_);
            Reason.description_ = peer_ ? tr("%1의 설정 › 접속 허용에서 ‘터미널 · 명령 실행’을 켜세요.").arg(name_)
                : tr("이 계정은 파일 전송만 할 수 있습니다.");
        } else if (Code == "shell.elevated") {
            Reason.title_ = tr("%1에서 터미널을 열 수 없습니다").arg(name_);
            Reason.description_ = tr("%1의 HyperCommander가 관리자 권한으로 실행 중입니다. 보통 권한으로 다시 실행하세요.").arg(name_);
        } else if (Code == "shell.engine") {
            Reason.title_ = tr("터미널을 시작하지 못했습니다");
            Reason.description_ = tr("HyperCommander의 설치 파일이 없거나 손상되었습니다. 다시 설치한 뒤 시도하세요.");
        } else if (Code == "shell.limit") {
            Reason.title_ = tr("%1에서 터미널을 더 열 수 없습니다").arg(name_);
            Reason.description_ = tr("쓰지 않는 터미널 탭을 닫은 뒤 다시 시도하세요.");
        }
        band_->setTone(fm::style::Token::Danger);
        band_->setText(Reason.title_, QString(Reason.description_).replace('\n', ' '));
        Again->setText(tr("다시 시도"));
    }
    band_->show();
    emit changed();
}

void CTerminalPage::askClipboard(const QString& Text)
{
    if (state_ != State::Open || !isVisible()) return;
    const auto Shown = Text.size() > 200 ? Text.left(200) + QChar(0x2026) : Text;
    if (hc::ui::MessageDialog::question(this, tr("클립보드 쓰기"),
            tr("%1의 프로그램이 이 PC의 클립보드에 다음 내용을 넣으려고 합니다.").arg(name_) + "\n\n" + Shown) == QMessageBox::Yes)
        QGuiApplication::clipboard()->setText(Text);
}

std::optional<hc::remote::Location> CTerminalPage::reported() const
{
    // 대부분의 셸은 제목에 '사용자@서버: 폴더'를 쓴다. 이동할 위치를 정하는 데만 쓰고 실행하지 않는다.
    static const QRegularExpression Pattern("^[^\\s:]+@[^\\s:]+: ?(/.*)$");
    if (!peer_)
        if (const auto Match = Pattern.match(title_); Match.hasMatch())
            return RemotePanel::ParsePath("sftp://" + Key() + QString::fromLatin1(
                QByteArray(QStringEncoder(RemotePanel::Charset(profile_).constData())(Match.captured(1))).toPercentEncoding("/")));
    return {};
}

hc::remote::Location CTerminalPage::Folder() const { return reported().value_or(at_); }

bool CTerminalPage::StaysIn(const hc::remote::Location& Where) const
{
    if (const auto Now = reported()) return *Now == Where;
    return !moved_ && at_ == Where;
}

QString CTerminalPage::Prompt() const
{
    return RemotePanel::Prompt(Folder(), ConnectionProfiles());
}

QString CTerminalPage::Header() const
{
    switch (state_) {
    case State::Opening: return tr("연결 중");
    case State::Failed: return tr("연결 안 됨");
    case State::Ended:
    case State::Lost: return tr("셸 끝남");
    default: break;
    }
    const auto Grid = view_ ? view_->Grid() : QSize();
    return tr("%1 × %2 · %3").arg(Grid.width()).arg(Grid.height()).arg(peer_ ? QString("PowerShell") : QString("xterm-256color"));
}

QString CTerminalPage::StatusLeft() const
{
    const QLocale Numbers;
    return tr("되돌려 볼 줄 %1 / %2").arg(Numbers.toString(history_), Numbers.toString(limit_));
}

QString CTerminalPage::StatusRight() const
{
    if (state_ == State::Lost) return tr("%1에 끊김").arg(endedAt_);
    if (state_ == State::Ended) return tr("%1에 끝남").arg(endedAt_);
    if (state_ == State::Failed) return {};
    QStringList Parts{peer_ ? QString("UTF-8") : QString::fromLatin1(RemotePanel::Charset(profile_))};
    if (peer_) Parts.append(tr("%1의 보통 권한").arg(name_));
    else if (shell_ && !shell_->Shell().isEmpty()) Parts.append(tr("셸 %1").arg(shell_->Shell()));
    if (const auto Trip = RemotePanel::Sessions::Shared().links_.value(Key()).trip_; Trip >= 0) Parts.append(tr("응답 %1 ms").arg(Trip));
    return Parts.join(" · ");
}

void CTerminalPage::Copy() { if (view_) view_->Copy(); }
void CTerminalPage::Paste() { if (view_ && state_ == State::Open) view_->Paste(); }
void CTerminalPage::Find() { if (view_) view_->Find(); }
void CTerminalPage::Clear() { if (view_) view_->Clear(); }
bool CTerminalPage::HasInputFocus() const { return view_ && view_->hasFocus(); }

void CTerminalPage::EnsureKeyboardFocusOnView() const
{
    if (view_) view_->setFocus(Qt::OtherFocusReason);
}

void CTerminalPage::CloseView()
{
    if (shell_) shell_->Close();
}
