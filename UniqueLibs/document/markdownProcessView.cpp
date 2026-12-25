#include "stdafx.h"
#include "markdownProcessView.hpp"
#include "documentWebProcess.hpp"
#include "HyperCommanderUpdater/updatePromotion.hpp"
#include "HyperCommanderUpdater/updateTransaction.hpp"
#include <QFileInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QProcess>
#include <QCoreApplication>
#include <QJsonDocument>
#include <QTimer>
#include <QUuid>
#include <QResizeEvent>
#include <QApplication>
#include <utility>
#include <qt_windows.h>

namespace hc::document
{
namespace
{
QString ProgramPath(const QString &Helper)
{
    return QCoreApplication::applicationDirPath() + "/" + Helper + ".exe";
}
} // namespace

// One helper process with its connection, Job and window. It belongs to the view that shows a document. Between
// documents it belongs to nobody and waits: at most one per process, for a limited time, with an empty page.
class PreviewHelper final : public QObject
{
  public:
    PreviewHelper(const QString &Name, const QStringList &Arguments)
        : QObject(qApp), name_(Name), arguments_(Arguments)
    {
        All.append(this);
        startup_.setSingleShot(true);
        startup_.setInterval(15000);
        connect(&startup_, &QTimer::timeout, this, [this] {
            fail(MarkdownProcessView::tr("미리보기 시작 시간이 초과되었습니다. 새로고침으로 다시 시도하세요."));
        });
        idle_.setSingleShot(true);
        connect(&idle_, &QTimer::timeout, this, &PreviewHelper::Discard);
        connect(&server_, &QLocalServer::newConnection, this, [this] {
            auto *Incoming = server_.nextPendingConnection();
            if (socket_)
            {
                Incoming->deleteLater();
                return;
            }
            socket_ = Incoming;
            connect(Incoming, &QLocalSocket::readyRead, this, &PreviewHelper::receive);
        });
        // While the application object still serves the process and the socket.
        connect(qApp, &QCoreApplication::aboutToQuit, this, [this] { if (!owner_) Discard(); });
    }
    ~PreviewHelper() override
    {
        close();
        All.removeOne(this);
    }
    // The reason when it did not start.
    QString Start()
    {
        token_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
        server_.setSocketOptions(QLocalServer::UserAccessOption);
        if (!server_.listen(name_ + "-" + token_))
            return server_.errorString();
        job_ = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits{};
        Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!job_ || !SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &Limits, sizeof(Limits)))
            return MarkdownProcessView::tr("미리보기 프로세스 보호를 설정할 수 없습니다.");
        auto *Process = new QProcess(qApp);
        process_ = Process;
        // By name: it outlives this object, and possibly the library that holds this code.
        connect(Process, SIGNAL(finished(int,QProcess::ExitStatus)), Process, SLOT(deleteLater()));
        connect(Process, &QProcess::started, this, [this, Process] {
            const auto Handle = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, DWORD(Process->processId()));
            const bool Ok = Handle && AssignProcessToJobObject(job_, Handle);
            if (Handle)
                CloseHandle(Handle);
            if (!Ok)
                fail(MarkdownProcessView::tr("미리보기 프로세스를 격리할 수 없습니다."));
        });
        connect(Process, &QProcess::errorOccurred, this, [this, Process] { fail(Process->errorString()); });
        connect(Process, &QProcess::finished, this, [this] {
            fail(MarkdownProcessView::tr("미리보기가 종료되었습니다. 새로고침으로 다시 시도하세요."));
        });
        Process->setProgram(ProgramPath(name_));
        Process->setArguments(QStringList{server_.serverName(), token_} + arguments_);
        Process->setProcessChannelMode(QProcess::ForwardedErrorChannel);
        startup_.start();
        Process->start();
        return {};
    }
    // Ends the process. This object goes with the next event loop turn: the caller may be inside one of its signals.
    void Discard()
    {
        owner_ = nullptr;
        close();
        deleteLater();
    }
    // The owner is going away: wait for the next document instead of ending with this one.
    void Leave()
    {
        owner_ = nullptr;
        if (!clearDocument())
        {
            Discard();
            return;
        }
        if (Idle && Idle != this)
            Idle->Discard();
        Idle = this;
        idle_.start(IdleLifetime);
    }
    void Write(const QJsonObject &Message)
    {
        if (socket_ && socket_->bytesToWrite() < 32 * 1024 * 1024)
            socket_->write(QJsonDocument(Message).toJson(QJsonDocument::Compact) + '\n');
    }
    static PreviewHelper *Take(const QString &Name, const QStringList &Arguments)
    {
        if (!Idle || Idle->name_ != Name || Idle->arguments_ != Arguments)
            return nullptr;
        auto *Found = std::exchange(Idle, nullptr).data();
        Found->idle_.stop();
        return Found;
    }
    bool Matches(const QString &Name, const QStringList &Arguments) const { return name_ == Name && arguments_ == Arguments; }

    MarkdownProcessView *owner_ = nullptr;
    HWND window_ = nullptr;
    QPointer<QProcess> process_;
    // The page is loaded and shows no document yet, or the owner's.
    bool ready_ = false;
    inline static QList<PreviewHelper *> All;
    inline static QPointer<PreviewHelper> Idle;
    inline static int IdleLifetime = 60000;

  private:
    // The window leaves the owner before that window is destroyed, which would destroy it too, and the page of the
    // document is replaced: the helper answers "reset" with a new "ready" once a page that never saw it is loaded.
    bool clearDocument()
    {
        if (!process_ || process_->state() == QProcess::NotRunning || QCoreApplication::closingDown())
            return false;
        // Still starting: it has not been given any document.
        if (!ready_)
            return true;
        // These calls wait for the helper's GUI thread. One that does not answer is of no use to the next document.
        DWORD Pid = 0;
        DWORD_PTR Reply = 0;
        GetWindowThreadProcessId(window_, &Pid);
        if (Pid != DWORD(process_->processId()) || !SendMessageTimeoutW(window_, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 100, &Reply))
            return false;
        GUITHREADINFO Info{sizeof(GUITHREADINFO)};
        if (GetGUIThreadInfo(0, &Info) && (Info.hwndFocus == window_ || IsChild(window_, Info.hwndFocus)))
            SetFocus(nullptr);
        ShowWindow(window_, SW_HIDE);
        SetLastError(0);
        if (!SetParent(window_, nullptr) && GetLastError() != 0)
            return false;
        SetWindowLongPtrW(window_, GWL_STYLE, (GetWindowLongPtrW(window_, GWL_STYLE) & ~WS_CHILD) | WS_POPUP);
        ready_ = false;
        startup_.start();
        Write({{"type", "reset"}, {"session", ++session_}});
        return true;
    }
    // An empty reason ends it without a message.
    void fail(const QString &Reason)
    {
        auto *Owner = owner_;
        Discard();
        if (Owner)
            Owner->helperFailed(Reason);
    }
    void close()
    {
        if (Idle == this)
            Idle = nullptr;
        startup_.stop();
        idle_.stop();
        ready_ = false;
        window_ = nullptr;
        input_.clear();
        server_.close();
        if (socket_)
        {
            disconnect(socket_, nullptr, this, nullptr);
            socket_->abort();
            socket_->deleteLater();
            socket_ = nullptr;
        }
        if (process_)
        {
            auto *Process = process_.data();
            disconnect(Process, nullptr, this, nullptr);
            if (Process->state() != QProcess::NotRunning)
                Process->kill();
            else
                Process->deleteLater();
            process_ = nullptr;
        }
        if (job_)
        {
            CloseHandle(job_);
            job_ = nullptr;
        }
    }
    void receive()
    {
        input_ += socket_->readAll();
        if (input_.size() > 4 * 1024 * 1024)
        {
            fail({});
            return;
        }
        while (input_.contains('\n'))
        {
            const auto End = input_.indexOf('\n');
            const auto Message = QJsonDocument::fromJson(input_.left(End)).object();
            input_.remove(0, End + 1);
            if (ready_)
            {
                if (owner_)
                    emit owner_->Reported(Message);
                else if (Message["type"] == "error")
                {
                    fail({});
                    return;
                }
                continue;
            }
            // What a helper sends until its reset is done still belongs to the previous document.
            if (session_ && (Message["type"] != "ready" || Message["session"].toInteger() != session_))
                continue;
            if (Message["type"] != "ready" || Message["token"].toString() != token_ || !process_)
            {
                fail({});
                return;
            }
            const auto Window = reinterpret_cast<HWND>(Message["window"].toString().toULongLong());
            DWORD Pid = 0;
            GetWindowThreadProcessId(Window, &Pid);
            if (!Window || Pid != DWORD(process_->processId()))
            {
                fail({});
                return;
            }
            window_ = Window;
            ready_ = true;
            startup_.stop();
            if (owner_ && !owner_->attach())
            {
                fail({});
                return;
            }
        }
    }
    QString name_;
    QStringList arguments_;
    QLocalServer server_;
    QPointer<QLocalSocket> socket_;
    QByteArray input_;
    QString token_;
    QTimer startup_, idle_;
    void *job_ = nullptr;
    // Counts the resets; the reply to one carries its number.
    qint64 session_ = 0;
};

MarkdownProcessView::MarkdownProcessView(QWidget *Parent, bool Html)
    // A restarted helper starts at 100 %; the owner's zoom and menu coordinates assume the last value.
    : MarkdownProcessView(QStringLiteral("hc-markdown-render"), {"render", "shortcuts", "zoom"}, Parent)
{
    if (Html) arguments_ << "--html";
    reusable_ = true;
}
MarkdownProcessView::MarkdownProcessView(const QString &Helper, const QStringList &Replayed, QWidget *Parent)
    : QWidget(Parent), helper_(Helper), replayed_(Replayed)
{
    setObjectName("markdownPreview");
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_NativeWindow);
    // The owner draws the preview menu; nothing falls through to the window's menus.
    setContextMenuPolicy(Qt::CustomContextMenu);
}
MarkdownProcessView::~MarkdownProcessView()
{
    if (process_ && reusable_)
        std::exchange(process_, nullptr)->Leave();
    Stop();
}
void MarkdownProcessView::Prepare(const QString &Helper, const QStringList &Arguments)
{
    // One that runs is enough: it waits already, or it belongs to the document this one replaces.
    for (const auto *Running : std::as_const(PreviewHelper::All))
        if (Running->process_ && Running->Matches(Helper, Arguments))
            return;
    // A missing helper is reported, and copied into place, by the view.
    if (!QFileInfo::exists(ProgramPath(Helper)))
        return;
    auto *Started = new PreviewHelper(Helper, Arguments);
    if (Started->Start().isEmpty())
        Started->Leave();
    else
        Started->Discard();
}
void MarkdownProcessView::ReleaseIdle()
{
    // Also those that ended and wait for deleteLater, which would run code of the unloaded library.
    for (auto *Left : QList(PreviewHelper::All))
        if (!Left->owner_)
            delete Left;
}
void MarkdownProcessView::SetIdleLifetime(int Milliseconds)
{
    PreviewHelper::IdleLifetime = Milliseconds;
}
qint64 MarkdownProcessView::IdleProcessId()
{
    return PreviewHelper::Idle && PreviewHelper::Idle->process_ ? PreviewHelper::Idle->process_->processId() : 0;
}
void MarkdownProcessView::start(bool Reuse)
{
    if (process_ || missing_)
        return;
    if (auto *Waiting = Reuse && reusable_ ? PreviewHelper::Take(helper_, arguments_) : nullptr)
    {
        process_ = Waiting;
        Waiting->owner_ = this;
        if (!Waiting->ready_ || attach())
            return;
        Stop();
    }
    // Updaters older than the helper deliver it under Libs/RootFiles, as does a new portable ZIP;
    // HyperCommander copies it beside itself shortly after it starts. HyperEditor can open a
    // document first, so make the same verified copy here. The carried copy is never run: its
    // Qt runtime is the one beside the program.
    const auto Program = ProgramPath(helper_);
    if (!QFileInfo::exists(Program))
    {
        const auto Result = hc::update::PromoteRootFiles(hc::update::ExecutableRoot());
        if (!QFileInfo::exists(Program))
        {
            missing_ = true;
            const auto Name = helper_ + ".exe";
            const auto Reason = Result.status_ == hc::update::PromotionStatus::Busy
                ? tr("다른 미리보기나 HyperCompare가 실행 중이라 %1을 설치 폴더로 옮기지 못했습니다. 그 창을 닫은 뒤 다시 시도하세요.").arg(Name)
                : Result.win32_ == ERROR_ACCESS_DENIED
                ? tr("설치 폴더에 쓸 권한이 없어 %1을 옮기지 못했습니다. HyperCommander를 실행하면 관리자 권한으로 옮길 수 있습니다.").arg(Name)
                : QFileInfo::exists(QCoreApplication::applicationDirPath() + "/Libs/RootFiles/" + Name)
                ? tr("미리보기 프로그램 %1이 설치 폴더에 없습니다. HyperCommander를 한 번 실행하거나 Libs\\RootFiles의 %1을 설치 폴더로 복사한 뒤 다시 시도하세요.").arg(Name)
                : tr("미리보기 프로그램 %1이 설치 폴더에 없습니다. 최신 Portable ZIP으로 다시 설치하세요.").arg(Name);
            emit Reported({{"type", "error"}, {"message", Result.error_.empty() ? Reason : Reason + "\n" + QString::fromStdString(Result.error_)}});
            return;
        }
    }
    auto *Started = new PreviewHelper(helper_, arguments_);
    process_ = Started;
    Started->owner_ = this;
    if (const auto Reason = Started->Start(); !Reason.isEmpty())
    {
        Stop();
        emit Reported({{"type", "error"}, {"message", Reason}});
    }
}
void MarkdownProcessView::Stop()
{
    missing_ = false;
    child_ = 0;
    if (process_)
        std::exchange(process_, nullptr)->Discard();
}
void MarkdownProcessView::helperFailed(const QString &Message)
{
    process_ = nullptr;
    Stop();
    if (!Message.isEmpty())
        emit Reported({{"type", "error"}, {"message", Message}});
}
void MarkdownProcessView::Restart()
{
    Stop();
    start(false);
}
void MarkdownProcessView::Send(const QJsonObject &Message, bool StartIfNeeded)
{
    const bool Kept = replayed_.contains(Message["type"].toString());
    if (Kept)
        replay_[Message["type"].toString()] = Message;
    const bool Starting = StartIfNeeded && !process_;
    if (Starting)
        start();
    // A waiting helper attaches at once and has then been sent the kept messages.
    if (process_ && process_->ready_ && !(Starting && Kept))
        process_->Write(Message);
}
bool MarkdownProcessView::attach()
{
    const auto Window = process_->window_;
    SetWindowLongPtrW(Window, GWL_STYLE, (GetWindowLongPtrW(Window, GWL_STYLE) & ~WS_POPUP) | WS_CHILD);
    SetLastError(0);
    const auto Old = SetParent(Window, reinterpret_cast<HWND>(winId()));
    if (!Old && GetLastError() != 0)
        return false;
    child_ = quintptr(Window);
    resizeChild(true);
    ShowWindow(Window, SW_SHOWNOACTIVATE);
    process_->Write({{"type", "attached"}});
    // A pending request remains valid only while the preview still owns Qt focus.
    const auto Root = GetAncestor(reinterpret_cast<HWND>(window()->effectiveWinId()), GA_ROOT);
    if (focusRequested_ && hasFocus() && isVisible() && Root && GetAncestor(GetForegroundWindow(), GA_ROOT) == Root
        && !QApplication::activeModalWidget() && !QApplication::activePopupWidget())
    {
        SetFocus(Window);
        process_->Write({{"type", "focus"}});
    }
    for (const auto &Type : std::as_const(replayed_))
        if (const auto Message = replay_.value(Type); !Message.isEmpty())
            process_->Write(Message);
    return true;
}
void MarkdownProcessView::resizeChild(bool Now)
{
    if (!child_)
        return;
    const auto Child = reinterpret_cast<HWND>(child_);
    // The preview window belongs to the helper's GUI thread, and Windows joins that thread's
    // input queue with this one's. SetWindowPos on it waits until the helper has handled the
    // move; while the helper renders, keys typed in the source wait with it.
    static const auto Message = RegisterWindowMessageW(WebSurfaceResizeMessage);
    if (!Now && Message && PostMessageW(Child, Message, 0, 0))
        return;
    RECT R{};
    if (GetClientRect(reinterpret_cast<HWND>(winId()), &R))
        SetWindowPos(Child, nullptr, 0, 0, R.right, R.bottom, SWP_NOACTIVATE | SWP_NOZORDER);
}
void MarkdownProcessView::resizeEvent(QResizeEvent *Event)
{
    QWidget::resizeEvent(Event);
    resizeChild();
}
bool MarkdownProcessView::HasFocus() const
{
    // A hidden preview is never the input. Hiding it (switching to the source) leaves the Win32 focus in the
    // helper's window; counting that would send the focus back into the hidden preview instead of the source.
    if (!isVisible())
        return false;
    GUITHREADINFO Info{sizeof(GUITHREADINFO)};
    const auto Window = reinterpret_cast<HWND>(child_);
    return Window && GetGUIThreadInfo(0, &Info) && (Info.hwndFocus == Window || IsChild(Window, Info.hwndFocus));
}
void MarkdownProcessView::FocusInput()
{
    focusRequested_ = true;
    setFocus(Qt::OtherFocusReason);
    if (process_ && process_->ready_ && isVisible()) Send({{"type", "focus"}});
}
void MarkdownProcessView::focusInEvent(QFocusEvent *Event)
{
    QWidget::focusInEvent(Event);
    focusRequested_ = true;
    if (process_ && process_->ready_) Send({{"type", "focus"}});
}
} // namespace hc::document
