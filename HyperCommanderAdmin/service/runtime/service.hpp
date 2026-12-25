#pragma once

/// 공통 라이브러리
#include "commonLibs/remote/admin/approval.hpp"
#include "commonLibs/remote/ipc/pipe.hpp"

namespace hc::remote::admin
{
#ifdef HC_ADMIN_VM_FIXTURE
inline constexpr wchar_t Name[] = L"HyperCommanderAdminVmFixture";
inline constexpr wchar_t PipeName[] = L"\\\\.\\pipe\\HyperCommanderAdminVmFixture.v1";
inline constexpr char Client[] = "hc_admin_vm.exe";
inline constexpr char Image[] = "hc_admin_vm.exe";
inline constexpr char Folder[] = "/HyperCommanderAdminVmFixture";
#else
inline constexpr wchar_t Name[] = L"HyperCommanderAdmin";
inline constexpr wchar_t PipeName[] = L"\\\\.\\pipe\\HyperCommanderAdmin.v1";
inline constexpr char Client[] = "HyperCommander.exe";
inline constexpr char Image[] = "HyperCommanderAdmin.exe";
inline constexpr char Folder[] = "/HyperCommander/AdminService";
#endif

struct Policy
{
    Context context_;
    QString product_, root_;
    QByteArray rootId_;
    int actions_ = 0;
    QList<QPair<QString, QByteArray>> additional_;
    bool CheckRoots() const;
    auto Root(int Index) const { return Index ? additional_.value(Index - 1) : qMakePair(root_, rootId_); }
    QByteArray EncodePolicy() const;
    static std::optional<Policy> Parse(const QByteArray& Bytes);
};

enum class Verb { Issue = 1, Execute, Revoke, Update, Poll, Cancel };
enum class Audit { Ok, Caller, Protocol, Registration, Session, Operation, Approval, File, Stopped, UpdateFailed };
QString DataRoot();
void Report(Audit Reason, const QByteArray& Correlation, int Operation = -1, int Count = 0);
bool Allowed(int Action);
enum Option { Tree = 1, Replace = 2, Move = 4 };
using Progress = std::function<bool(int Index, qint64 Bytes, int Result, const QByteArray& Detail)>;
bool Inspect(const Policy& P, Job& Request, bool Execute, Progress Notify = {});
int ApprovedJob(const QString& Id);
class Workers
{
public:
    struct State;
    ~Workers();
    bool Start(HANDLE Token, const Policy& P, const Signed& Approval, const QByteArray& Id);
    QByteArray Poll(const Context& C, const QByteArray& Id, bool Cancel);
    void Revoke(const QByteArray& Peer);
private:
    QHash<QByteArray, std::shared_ptr<State>> running_;
};
QByteArray RootId(const QString& Path);
bool MatchCaller(HANDLE Pipe, HANDLE Process, DWORD Pid, DWORD Session);
int Dispatch();
}
