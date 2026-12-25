#include "stdafx.h"

/// 모듈
#include "../../pluginHost/remote/quote.hpp"

/// 외부 라이브러리
#include <libssh/callbacks.h>
#include <libssh/libssh.h>
#include <libssh/server.h>
#include <winsock2.h>
#include <ws2tcpip.h>
/// 플랫폼/프레임워크 헤더파일
#include <QFile>
#include <QCryptographicHash>
#include <QProcess>
#include <QCoreApplication>
#include <QScopeGuard>
#include <QUuid>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>
#include "sftp.hpp"
#include "shell.hpp"
using namespace std::chrono_literals;
namespace
{
    void event(const char *Kind)
    {
        printf("%s\n", Kind);
        fflush(stdout);
    }
    void bridge(ssh_session S, ssh_channel C, int Port)
    {
        auto Fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in A{};
        A.sin_family = AF_INET;
        A.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        A.sin_port = htons(u_short(Port));
        if (connect(Fd, reinterpret_cast<sockaddr *>(&A), sizeof A))
        {
            closesocket(Fd);
            return;
        }
        u_long One = 1;
        ioctlsocket(Fd, FIONBIO, &One);
        char B[8192];
        auto End = std::chrono::steady_clock::now() + 30s;
        while (std::chrono::steady_clock::now() < End && ssh_is_connected(S) && !ssh_channel_is_eof(C))
        {
            int N = recv(Fd, B, sizeof B, 0);
            if (!N || (N < 0 && WSAGetLastError() != WSAEWOULDBLOCK))
                break;
            const bool Moved = N > 0;
            if (N > 0 && ssh_channel_write(C, B, N) != N)
                break;
            N = ssh_channel_read_nonblocking(C, B, sizeof B, 0);
            if (N == SSH_ERROR || (N > 0 && send(Fd, B, N, 0) != N))
                break;
            // A sleep lasts a whole timer tick and would hide the pace of the client.
            WSAPOLLFD Ready[]{{Fd, POLLRDNORM, 0}, {ssh_get_fd(S), POLLRDNORM, 0}};
            if (!Moved && N <= 0)
                WSAPoll(Ready, 2, 20);
        }
        closesocket(Fd);
    }
    // The live child inherits this job. Closing the fixture also closes every pipe and child.
    QByteArray Password;
    LONG *Packets = nullptr;
    bool liveJob()
    {
        HANDLE Job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION Info{};
        Info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        return Job && SetInformationJobObject(Job, JobObjectExtendedLimitInformation, &Info, sizeof Info) &&
               AssignProcessToJobObject(Job, GetCurrentProcess());
    }
    void relay(ssh_channel C)
    {
        QProcess Server;
        Server.start(qEnvironmentVariable("HC_SFTP_SERVER"), QStringList{});
        if (!Server.waitForStarted(3000))
            return;
        auto Close = qScopeGuard([&] {
            Server.closeWriteChannel();
            if (!Server.waitForFinished(1000))
                Server.kill();
        });
        // One response per SFTP packet, including INIT. Forward both frames verbatim.
        for (;;)
        {
            QByteArray Request(4, Qt::Uninitialized);
            if (!FixtureFs::exact(C, Request.data(), 4))
                return;
            auto N = qFromBigEndian<quint32>(Request.constData());
            if (!N || N > 1048576)
                return;
            Request.resize(4 + N);
            if (!FixtureFs::exact(C, Request.data() + 4, N) || Server.write(Request) != Request.size())
                return;
            InterlockedIncrement(Packets + quint8(Request.at(4)));
            auto wait = [&](int Size) {
                while (Server.bytesAvailable() < Size)
                    if (!Server.waitForReadyRead(5000))
                        return false;
                return true;
            };
            if (!wait(4))
                return;
            auto Size = qFromBigEndian<quint32>(Server.peek(4).constData());
            if (!Size || Size > 1048576 || !wait(4 + Size))
                return;
            auto Reply = Server.read(4 + Size);
            if (ssh_channel_write(C, Reply.constData(), uint32_t(Reply.size())) != Reply.size())
                return;
        }
    }
    FixtureFs Fs;
    // Answer known digest probes against the in-memory fixture. Never run a command.
    int compareProbe(ssh_session, ssh_message Message, void *State)
    {
        const auto Type = ssh_message_type(Message), Kind = ssh_message_subtype(Message);
        if (Type == SSH_REQUEST_CHANNEL_OPEN && Kind == SSH_CHANNEL_SESSION) {
            if (auto Channel = ssh_message_channel_request_open_reply_accept(Message))
                static_cast<std::vector<ssh_channel> *>(State)->push_back(Channel);
            return 0;
        }
        if (Type != SSH_REQUEST_CHANNEL || Kind != SSH_CHANNEL_REQUEST_EXEC) return 1;
        const QByteArray Command = ssh_message_channel_request_command(Message);
        auto Channel = ssh_message_channel_request_channel(Message);
        QByteArray Output;
        if (Command == "printf '%s' \"$0\"") Output = "/bin/sh";
        else if (const auto At = Command.indexOf("sha256sum < '") + 13; At >= 13) {
            const auto Path = Command.mid(At, Command.indexOf("' & p=") - At);
            if (Command == hc::remote::Interruptible("sha256sum < " + hc::remote::Quote(Path)) && Fs.nodes_.contains(Path)) Output = QCryptographicHash::hash(Fs.nodes_.value(Path).data_, QCryptographicHash::Sha256).toHex();
        }
        ssh_message_channel_request_reply_success(Message);
        if (!Output.isEmpty()) ssh_channel_write(Channel, Output.constData(), unsigned(Output.size()));
        ssh_channel_request_send_exit_status(Channel, Output.isEmpty() ? 1 : 0);
        ssh_channel_send_eof(Channel);
        ssh_channel_close(Channel);
        return 0;
    }
    int serve(ssh_bind Bind, const std::string &Mode, int Target, int Delay, ssh_key Authorized,
              ssh_session Accepted = nullptr)
    {
        auto S = Accepted ? Accepted : ssh_new();
        if (!S || (!Accepted && ssh_bind_accept(Bind, S) != SSH_OK))
            return 2;
        int On = 1;
        setsockopt(ssh_get_fd(S), IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<char *>(&On), sizeof On);
        event("connected");
        if (Delay > 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(Delay));
        if (Mode == "drop" || ssh_handle_key_exchange(S) != SSH_OK)
        {
            ssh_free(S);
            return 0;
        }
        bool Interactive = Mode == "otp" || Mode == "kbd" || Mode == "partial";
        int Methods = Authorized    ? SSH_AUTH_METHOD_PUBLICKEY
                      : Interactive ? SSH_AUTH_METHOD_INTERACTIVE
                                    : SSH_AUTH_METHOD_PASSWORD;
        ssh_set_auth_methods(S, Methods);
        bool Auth = false;
        int Round = 0;
        std::vector<ssh_channel> Channels;
        while (auto M = ssh_message_get(S))
        {
            auto T = ssh_message_type(M), K = ssh_message_subtype(M);
            if (T == SSH_REQUEST_SERVICE)
                ssh_message_service_reply_success(M);
            else if (!Auth && T == SSH_REQUEST_AUTH)
            {
                bool Good = false, Asked = false;
                if (K == SSH_AUTH_METHOD_PUBLICKEY && Authorized && ssh_message_auth_pubkey(M))
                {
                    Good = ssh_key_cmp(ssh_message_auth_pubkey(M), Authorized, SSH_KEY_CMP_PUBLIC) == 0 &&
                           ssh_message_auth_publickey_state(M) == SSH_PUBLICKEY_STATE_VALID;
                    event("publickey");
                }
                else if (!Authorized && K == SSH_AUTH_METHOD_PASSWORD)
                {
                    event("password");
                    auto Value = ssh_message_auth_password(M);
                    Good =
                        Mode != "reject" && !Interactive && Value &&
                        (Mode == "live" ? QByteArrayView(Value) == Password : std::string_view(Value) == "fixture-password");
                }
                else if (K == SSH_AUTH_METHOD_INTERACTIVE && Interactive)
                {
                    if (ssh_message_auth_kbdint_is_response(M))
                    {
                        auto Answer = ssh_userauth_kbdint_getanswer(S, 0);
                        if (Answer && std::string_view(Answer) == (Mode == "kbd" && !Round ? "fixture-password" : "123456"))
                            ++Round;
                        else
                            Round = -1;
                    }
                    if (Round == 2)
                        Good = true;
                    else if (Round >= 0)
                    {
                        const char *Prompt = Round ? "Second code" : Mode == "kbd" ? "PassWord:" : "First code";
                        char Echo = char(Round);
                        ssh_message_auth_interactive_request(M, "OTP", "Challenge", 1, &Prompt, &Echo);
                        Asked = true;
                        event("otp");
                    }
                }
                if (Good && Mode == "partial" && K == SSH_AUTH_METHOD_PUBLICKEY)
                {
                    Methods = SSH_AUTH_METHOD_INTERACTIVE;
                    ssh_set_auth_methods(S, Methods);
                    ssh_message_auth_set_methods(M, Methods);
                    ssh_message_auth_reply_success(M, 1);
                }
                else if (Good)
                {
                    Auth = ssh_message_auth_reply_success(M, 0) == SSH_OK;
                    if (Auth)
                        event("authenticated");
                }
                else if (!Asked)
                {
                    ssh_message_auth_set_methods(M, Methods);
                    ssh_message_reply_default(M);
                }
            }
            else if (Auth && T == SSH_REQUEST_CHANNEL_OPEN && K == SSH_CHANNEL_SESSION)
            {
                if (auto C = ssh_message_channel_request_open_reply_accept(M))
                {
                    Channels.push_back(C);
                    event("channel");
                }
            }
            else if (Auth && T == SSH_REQUEST_CHANNEL_OPEN && K == SSH_CHANNEL_DIRECT_TCPIP && Target > 0 &&
                     ssh_message_channel_request_open_destination_port(M) == Target &&
                     std::string_view(ssh_message_channel_request_open_destination(M)) == "127.0.0.1")
            {
                if (auto C = ssh_message_channel_request_open_reply_accept(M))
                {
                    Channels.push_back(C);
                    event("forward");
                    bridge(S, C, Target);
                }
            }
            else if (Auth && T == SSH_REQUEST_CHANNEL && K == SSH_CHANNEL_REQUEST_SUBSYSTEM &&
                     (Mode == "sftp" || Mode == "sftp-recover" || Mode == "sftp-twice" || Mode == "design" || Mode == "resume" || Mode == "compare" ||
                      (Mode == "live" && QByteArray(ssh_message_channel_request_subsystem(M)) == "sftp")))
            {
                auto C = ssh_message_channel_request_channel(M);
                ssh_message_channel_request_reply_success(M);
                if (Mode == "live")
                {
                    relay(C);
                    ssh_message_free(M);
                    break;
                }
                Fs.retry_ = Mode == "resume";
                Fs.drop_ = false;
                if (Mode == "compare") ssh_set_message_callback(S, compareProbe, &Channels);
                Fs.serve(C);
                if (Mode == "compare") ssh_set_message_callback(S, nullptr, nullptr);
                if (Fs.drop_)
                {
                    event("sftp-drop");
                    ssh_message_free(M);
                    break;
                }
            }
            else if (Auth && Mode != "live" && T == SSH_REQUEST_CHANNEL && K == SSH_CHANNEL_REQUEST_EXEC)
            {
                auto C = ssh_message_channel_request_channel(M);
                ssh_message_channel_request_reply_success(M);
                if (QByteArray(ssh_message_channel_request_command(M)) == "echo hc-probe-ok")
                    ssh_channel_write(C, "hc-probe-ok", 11);
                else
                    ssh_channel_write(C, "fixture-ok", 10);
                ssh_channel_request_send_exit_status(C, 0);
                ssh_channel_send_eof(C);
                ssh_channel_close(C);
                event("exec");
                if (Mode == "disconnect")
                {
                    ssh_message_free(M);
                    std::this_thread::sleep_for(100ms);
                    break;
                }
            }
            else
                ssh_message_reply_default(M);
            ssh_message_free(M);
            if (Auth && Mode.starts_with("shell"))
            {
                FixtureShells{S, Fs, Mode == "shell-refused", Mode == "shell-asks", Mode == "shell-brief", Mode == "shell-design"}.Run();
                break;
            }
        }
        for (auto C : Channels)
            ssh_channel_free(C);
        ssh_disconnect(S);
        ssh_free(S);
        if (Mode == "sftp-twice") event("sftp-closed");
        return 0;
    }
} // namespace
int main(int argc, char **argv)
{
    QCoreApplication App(argc, argv);
    if (ssh_init() != SSH_OK)
        return 2;
    if (argc != 5)
        return 1;
    int Port = atoi(argv[2]), Target = atoi(argv[3]), Delay = atoi(argv[4]), Off = 0;
    if (Port < 0 || Port > 65535 || Target < 0 || Target > 65535 || Delay < 0 || Delay > 30000)
        return 1;
    ssh_key Key = nullptr;
    auto Bind = ssh_bind_new();
    if (std::string_view(argv[1]) == "dual")
    {
        ssh_key Rsa = nullptr;
        if (ssh_pki_generate(SSH_KEYTYPE_RSA, 2048, &Rsa) || ssh_bind_options_set(Bind, SSH_BIND_OPTIONS_IMPORT_KEY, Rsa))
            return 2;
        char *Data = nullptr;
        if (ssh_pki_export_pubkey_base64(Rsa, &Data))
            return 2;
        QFile File("rsa.pub");
        if (!File.open(QIODevice::WriteOnly | QIODevice::NewOnly) || File.write(Data) < 0)
            return 2;
        ssh_string_free_char(Data);
    }
    // A restarted server keeps its identity when the test names a key file.
    const auto KeyFile = qgetenv("HC_LOOPBACK_KEY");
    if (!KeyFile.isEmpty() && ssh_pki_import_privkey_file(KeyFile, nullptr, nullptr, nullptr, &Key) != SSH_OK &&
        (ssh_pki_generate(SSH_KEYTYPE_ED25519, 0, &Key) || ssh_pki_export_privkey_file(Key, nullptr, nullptr, nullptr, KeyFile)))
        return 2;
    if (!Bind || (!Key && ssh_pki_generate(SSH_KEYTYPE_ED25519, 0, &Key)) ||
        ssh_bind_options_set(Bind, SSH_BIND_OPTIONS_PROCESS_CONFIG, &Off) ||
        (std::string_view(argv[1]) == "live" &&
         ssh_bind_options_set(Bind, SSH_BIND_OPTIONS_BANNER, "OpenSSH_for_Windows_fixture")) ||
        ssh_bind_options_set(Bind, SSH_BIND_OPTIONS_BINDADDR, "127.0.0.1") ||
        ssh_bind_options_set(Bind, SSH_BIND_OPTIONS_BINDPORT, &Port) ||
        ssh_bind_options_set(Bind, SSH_BIND_OPTIONS_IMPORT_KEY, Key) || ssh_bind_listen(Bind))
        return 2;
    sockaddr_in Addr{};
    int Size = sizeof Addr;
    if (getsockname(ssh_bind_get_fd(Bind), reinterpret_cast<sockaddr *>(&Addr), &Size) ||
        Addr.sin_addr.s_addr != htonl(INADDR_LOOPBACK))
        return 3;
    ssh_key Authorized = nullptr;
    if (std::string_view(argv[1]) == "partial" || std::string_view(argv[1]) == "key" ||
        std::string_view(argv[1]) == "encrypted")
    {
        ssh_key User = nullptr;
        if (ssh_pki_generate(SSH_KEYTYPE_ED25519, 0, &User) || ssh_pki_export_privkey_to_pubkey(User, &Authorized))
            return 4;
        char *Pem = nullptr;
        auto Password = std::string_view(argv[1]) == "encrypted" ? "fixture-password" : nullptr;
        if (ssh_pki_export_privkey_base64(User, Password, nullptr, nullptr, &Pem))
            return 5;
        QFile F("fixture.key");
        if (!F.open(QIODevice::NewOnly | QIODevice::WriteOnly) || F.write(Pem) != qint64(strlen(Pem)))
            return 6;
        SecureZeroMemory(Pem, strlen(Pem));
        ssh_string_free_char(Pem);
        ssh_key_free(User);
    }
    unsigned char *Hash = nullptr;
    size_t HashSize = 0;
    if (ssh_get_publickey_hash(Key, SSH_PUBLICKEY_HASH_SHA256, &Hash, &HashSize) != SSH_OK)
        return 7;
    auto Pin = ssh_get_fingerprint_hash(SSH_PUBLICKEY_HASH_SHA256, Hash, HashSize);
    if (!Pin)
        return 7;
    printf("%u\n%s\n", ntohs(Addr.sin_port), Pin);
    ssh_string_free_char(Pin);
    ssh_clean_pubkey_hash(&Hash);
    fflush(stdout);
    if (std::string_view(argv[1]) == "live")
    {
        if (!liveJob())
            return 8;
        QFile Counts("counts");
        if (!Counts.open(QIODevice::ReadWrite | QIODevice::ExistingOnly) || Counts.size() != 1024 ||
            !(Packets = reinterpret_cast<LONG *>(Counts.map(0, 1024))))
            return 8;
        Password = QUuid::createUuid().toByteArray(QUuid::WithoutBraces);
        printf("%s\n", Password.constData());
        fflush(stdout);
        for (;;)
        {
            auto S = ssh_new();
            if (!S || ssh_bind_accept(Bind, S) != SSH_OK)
                return 9;
            std::thread([S] { serve(nullptr, "live", 0, 0, nullptr, S); }).detach();
        }
    }
    if (std::string_view(argv[1]).ends_with("design")) Fs.Design();
    int Code = serve(Bind, argv[1], Target, Delay, Authorized);
    while (!Code && std::string_view(argv[1]) == "design") Code = serve(Bind, argv[1], Target, Delay, Authorized);
    while (!Code && Fs.drop_ && std::string_view(argv[1]) == "resume")
    {
        Fs.drop_ = false;
        Code = serve(Bind, argv[1], Target, Delay, Authorized);
    }
    if (!Code && std::string_view(argv[1]) == "sftp-recover") {
        // Stop listening while a second editor restores its checkpoint. The key never leaves this process.
        auto Again = ssh_key_dup(Key);
        ssh_bind_free(Bind);
        event("offline");
        if (getchar() != 'r') return 0;
        Bind = ssh_bind_new();
        Port = ntohs(Addr.sin_port);
        if (!Bind || !Again || ssh_bind_options_set(Bind, SSH_BIND_OPTIONS_PROCESS_CONFIG, &Off) ||
            ssh_bind_options_set(Bind, SSH_BIND_OPTIONS_BINDADDR, "127.0.0.1") ||
            ssh_bind_options_set(Bind, SSH_BIND_OPTIONS_BINDPORT, &Port) ||
            ssh_bind_options_set(Bind, SSH_BIND_OPTIONS_IMPORT_KEY, Again) || ssh_bind_listen(Bind))
            return 10;
        event("online");
        Code = serve(Bind, argv[1], Target, Delay, Authorized);
    }
    if (!Code && (std::string_view(argv[1]) == "sftp-twice" || std::string_view(argv[1]) == "twice" || std::string_view(argv[1]) == "disconnect"))
        Code = serve(Bind, argv[1], Target, Delay, Authorized);
    while (!Code && std::string_view(argv[1]).starts_with("shell"))
        Code = serve(Bind, argv[1], Target, Delay, Authorized);
    if (Authorized)
        ssh_key_free(Authorized);
    ssh_bind_free(Bind);
    ssh_finalize();
    return Code;
}
