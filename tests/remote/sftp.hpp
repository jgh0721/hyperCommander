#pragma once
#include <QtEndian>
#include <QMap>
#include <QThread>
#include <QByteArray>
#include <QDateTime>

// Independent wire oracle. Only used by the isolated loopback SSH server.
struct FixtureFs
{
    using B = QByteArray;
    static B word(quint32 X)
    {
        X = qToBigEndian(X);
        return B(reinterpret_cast<char *>(&X), 4);
    }
    static B wide(quint64 X) { return word(quint32(X >> 32)) + word(quint32(X)); }
    static B str(B S) { return word(quint32(S.size())) + S; }
    static quint32 take(B &S)
    {
        if (S.size() < 4)
            return 0;
        auto V = qFromBigEndian<quint32>(S.constData());
        S.remove(0, 4);
        return V;
    }
    static B text(B &S)
    {
        auto N = take(S);
        auto V = S.left(N);
        S.remove(0, N);
        return V;
    }
    static bool exact(ssh_channel C, char *P, int N)
    {
        while (N > 0)
        {
            int R = ssh_channel_read(C, P, N, 0);
            if (R <= 0)
                return false;
            P += R;
            N -= R;
        }
        return true;
    }
    static constexpr quint64 Large = (1ULL << 32) + 2000000;
    // Concurrent tabs can open the same path on the same session.
    int serial_ = 0;
    QMap<B, int> offsets_;
    struct Node
    {
        B data_;
        quint32 mode_ = 0100644, time_ = 1001, uid_ = 10;
        B owner_ = "owner";
        // Reported size without holding the bytes.
        quint64 size_ = 0;
    };
    QMap<B, Node> nodes_{{"/.out.hc-part", {"occupied"}},
                         {"/recheck", {{}, 0040755}},
                         {"/recheck/first", {"one"}},
                         {"/recheck/second", {"two"}},
                         {"/korean", {{}, 0040755}},
                         {"/korean/\xC7\xD1\xB1\xDB.txt", {"ok"}},
                         {"/srv", {{}, 0040755}},
                         {"/srv/www", {{}, 0040755}},
                         {"/srv/www/app", {{}, 0040755}},
                         {"/srv/www/app/bin", {{}, 0040755}},
                         {"/srv/www/app/.env", {B(412, 'p')}},
                         {"/srv/www/app/compose.yml", {B(1939, 'a') + "\n"}},
                         {"/srv/www/app/config.yml", {B(2410, 'b')}},
                         {"/srv/www/app/deploy.sh", {B(3020, 'a'), 0100755}},
                         {"/srv/www/app/Makefile", {B(1200, 'a')}},
                         {"/srv/www/app/makefile", {B(310, 'x')}},
                         {"/srv/www/app/nginx.conf", {B(1150, 'b')}},
                         {"/srv/www/app/notes.txt", {B(96, 'p')}},
                         {"/srv/www/app/README.md", {B(4909, 'a') + "\n"}},
                         {"/srv/www/app/static", {{}, 0040755}},
                         {"/srv/www/app/static/a", {"x"}},
                         {"/srv/www/app/static/b", {"x"}},
                         {"/srv/www/app/static/c", {"x"}},
                         {"/srv/www/app/static/d", {"x"}},
                         {"/srv/www/app/static/e", {"x"}},
                         {"/cmp", {{}, 0040755}},
                         {"/cmp/Makefile", {"old", 0100755}},
                         {"/cmp/makefile", {"new"}},
                         {"/cmp/-한 글", {"test"}},
                         {"/cmp/empty", {}},
                         {"/cmp/link", {"Makefile", 0120777}},
                         {"/blocked", {{}, 0040755}},
                         {"/blocked/denied", {{}, 0040000}},
                         {"/many", {{}, 0040755}},
                         {"/retry.yml", {"\xef\xbb\xbfport: 8080\r\n", 0100755}},
                         {"/denied.yml", {"\xef\xbb\xbfport: 8080\r\n", 0100444}},
                         {"/config.yml", {"\xef\xbb\xbfport: 8080\r\n", 0100755}},
                         {B::fromHex("2fc7d1b1db2e747874"), {B::fromHex("c7d1b1db0d0a"), 0100755}},
                         {"/script-link", {"out", 0120777}},
                         {"/owned", {"old", 0100755, 1001, 33}},
                         {"/link", {"file0", 0120777}},
                         {"/", {{}, 0040755}}};
    bool drop_ = false, space_ = false;
    // The folder drawn on the design boards.
    void Design()
    {
        const B Folder = "/srv/www/app/";
        nodes_.removeIf([&](auto It) { return It.key().startsWith(Folder); });
        const auto Add = [&](const char* Name, int Mode, const char* Owner, int Month, int Day, int Hour, int Minute, quint64 Size = 0, B Data = {}) {
            const auto Time = quint32(QDateTime(QDate(2026, Month, Day), QTime(Hour, Minute)).toSecsSinceEpoch());
            nodes_[Folder + Name] = Node{Data, quint32(Mode), Time, 10, Owner, Data.isEmpty() ? Size : 0};
        };
        Add("bin", 0040755, "dev", 12, 20, 9, 14);
        Add("current", 0120777, "dev", 12, 20, 9, 15, 0, "1220");
        Add("1220", 0040755, "dev", 12, 20, 9, 14);
        Add("logs", 0040770, "app", 12, 24, 11, 2);
        Add("logs/app.log", 0100644, "app", 12, 24, 11, 2, 0, B(64, 'l'));
        Add("releases", 0040755, "dev", 12, 20, 9, 14);
        Add(".env", 0100640, "app", 11, 30, 18, 22, 412);
        Add("app.tar.gz", 0100644, "dev", 12, 20, 9, 12, 155398963);
        Add("compose.yml", 0100644, "dev", 12, 15, 13, 40, 1905);
        Add("config.yml", 0100664, "app", 12, 23, 17, 5, 0, B(2468, 'b'));
        Add("deploy.sh", 0100750, "dev", 12, 18, 10, 31, 3092);
        Add("nginx.conf", 0100644, "root", 10, 2, 8, 55, 1178);
        Add("README.md", 0100644, "dev", 12, 1, 16, 20, 0, B(4884, 'r'));
        nodes_["/photos"] = Node{{}, 0040755};
        nodes_["/photos/a.zip"] = Node{QByteArray::fromBase64(
            "UEsDBBQAAAAAAAAAIVzJCzFtBQAAAAUAAAAJAAAAaW5uZXIudHh0aW5uZXJQSwECFAAUAAAAAAAAACFcyQsxbQUAAAAFAAAACQAAAAAAAAAAAAAAAAAAAAAAaW5uZXIudHh0UEsFBgAAAAABAAEANwAAACwAAAAAAA==")};
        space_ = true;
    }
    QList<B> delayed_, disconnected_;
    bool retry_ = false;
    int writes_ = 0, batchOpen_ = 0, batchReads_ = 0;
    bool checkingOrigin_ = false;
    quint64 replayed_ = 0, downloadReplay_ = 0;
    static quint64 length(const B &Path) { return Path == "/file-h2.txt" ? (32ULL << 20) : Path == "/app.log" ? (3ULL << 30) : Large; }
    static bool large(const B &Path) { return Path.startsWith("/file") || Path == "/app.log"; }
    B attr(B Path)
    {
        auto &N = nodes_[Path];
        return word(15) + wide(large(Path) ? length(Path) : N.size_ ? N.size_ : quint64(N.data_.size())) + word(N.uid_) + word(20) + word(N.mode_) + word(1000) +
               word(N.time_);
    }
    B answer(int Kind, B Body)
    {
        auto Id = Body.left(4);
        Body.remove(0, 4);
        auto reply = [&](int Code, B Data) { return B(1, char(Code)) + Id + Data; };
        auto status = [&](int Code) { return reply(101, word(Code) + str({}) + str({})); };
        if (Kind == 1)
            return B(1, 2) + word(3) + str("limits@openssh.com") + str("1") + str("posix-rename@openssh.com") + str("1") +
                   str("fsync@openssh.com") + str("1") + str("copy-data") + str("1") +
                   (space_ ? str("statvfs@openssh.com") + str("2") : B());
        auto Path = text(Body);
        if (Path == "/file-h2.txt") {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            printf("document-%d\n", Kind);
            fflush(stdout);
        }
        if (Kind == 200 && Path == "limits@openssh.com")
            return reply(201, wide(262144) + wide(261120) + wide(131072) + wide(256));
        if (Kind == 200 && Path == "fsync@openssh.com")
        {
            auto Handle = text(Body);
            if (retry_ && Handle == "/.cancel-fsync.hc-part")
            {
                puts("cancel-fsync");
                fflush(stdout);
                (void)getchar();
            }
            if (Handle.startsWith("/.flush"))
            {
                printf("flushed\n");
                fflush(stdout);
            }
            return status(0);
        }
        if (Kind == 200 && Path == "statvfs@openssh.com")
            return reply(201, wide(4096) + wide(4096) + wide(131072000) + wide(55574528) + wide(55574528) + wide(1000) + wide(900) + wide(900)
                + wide(1) + wide(0) + wide(255));
        if (Kind == 200 && Path == "copy-data")
        {
            auto Source = text(Body);
            Body.remove(0, 16);
            auto Target = text(Body);
            if (!nodes_.contains(Source) || !nodes_.contains(Target))
                return status(2);
            nodes_[Target].data_ = nodes_[Source].data_;
            return status(0);
        }
        if (Kind == 18 || (Kind == 200 && Path == "posix-rename@openssh.com"))
        {
            if (Kind == 200)
                Path = text(Body);
            auto Target = text(Body);
            if (!nodes_.contains(Path))
                return status(2);
            if (checkingOrigin_ && Path == "/.origin.hc-part") return status(4);
            if (Kind == 18 && nodes_.contains(Target))
                return status(4);
            if (retry_ && Path.startsWith("/.group-ok-") && Path.count('.') == 3) {
                printf("group-published\n");
                fflush(stdout);
            }
            auto Node = nodes_.take(Path);
            nodes_[Target] = Node;
            if (Target == "/lost" || Target == "/group-lost-1")
                drop_ = true;
            return status(0);
        }
        if (Kind == 14)
        {
            if (nodes_.contains(Path))
                return status(4);
            nodes_[Path].mode_ = 0040755;
            return status(0);
        }
        if (Kind == 13 || Kind == 15)
        {
            if (!nodes_.remove(Path)) return status(2);
            if (retry_ && Path.startsWith("/.group-ok-partial-1.") && Path.count('.') == 3)
            {
                puts("cleaned-unknown");
                fflush(stdout);
            }
            if (retry_ && (Path.startsWith("/.group-0.") || Path.startsWith("/.group-1.") || Path.startsWith("/.group-2.")))
            {
                puts("cleaned-group");
                fflush(stdout);
            }
            return status(0);
        }
        if (Kind == 9 || (Kind == 10 && Path.startsWith("/.group-")))
        {
            if (!nodes_.contains(Path))
                return status(2);
            auto Flags = take(Body);
            if (Flags & 4)
                nodes_[Path].mode_ = (nodes_[Path].mode_ & 0170000) | (take(Body) & 07777);
            if (Flags & 8)
            {
                take(Body);
                nodes_[Path].time_ = take(Body);
            }
            return status(0);
        }
        if (Kind == 6)
        {
            if (!nodes_.contains(Path))
                return status(2);
            quint64 Offset = quint64(take(Body)) << 32;
            Offset += take(Body);
            auto Bytes = text(Body);
            if (Path.startsWith("/.full") || Offset > 2ULL * 1024 * 1024 * 1024)
                return status(4);
            if (retry_ && Path.startsWith("/.group-") && batchOpen_ > 1 && !disconnected_.contains("group"))
            {
                printf("group-open-%d\n", batchOpen_);
                fflush(stdout);
                disconnected_ << "group";
                drop_ = true;
                batchOpen_ = 0;
                return status(0);
            }
            auto &D = nodes_[Path].data_;
            if (Offset + Bytes.size() > D.size())
                D.resize(Offset + Bytes.size());
            memcpy(D.data() + Offset, Bytes.constData(), Bytes.size());
            // Hold the response until the client has requested cancellation.
            if (retry_ && (Path == "/.cancel-block.hc-part" || Path.startsWith("/.group-cancel-0.")))
            {
                puts(Path == "/.cancel-block.hc-part" ? "cancel-block" : "cancel-disconnected");
                fflush(stdout);
                (void)getchar();
            }
            if (Path.startsWith("/.retry.yml") && !disconnected_.contains("retry.yml")) {
                disconnected_ << "retry.yml";
                drop_ = true;
            }
            if (retry_ && !disconnected_.contains(Path) &&
                ((Path == "/.bounded.hc-part" && Offset >= 64 * 1024 * 1024) || (Path == "/.zero.hc-part" && Offset == 0) ||
                 ((Path == "/.middle.hc-part" || Path == "/.changed.hc-part") && Offset >= 1048576) ||
                 (Path == "/.last.hc-part" && Offset >= 2097152)))
            {
                if (Path == "/.changed.hc-part")
                    D[0] ^= 1;
                disconnected_ << Path;
                drop_ = true;
            }
            return status(0);
        }
        if (Kind == 4)
        {
            if (Path == "/.origin.hc-part") checkingOrigin_ = false;
            if (Path.startsWith("/.group-race-0.") && !nodes_.contains("/group-race-0"))
                nodes_["/group-race-0"] = Node{"other"};
            if (Path.startsWith("/group-") && batchReads_) --batchReads_;
            if (Path.startsWith("/.group-") && batchOpen_) --batchOpen_;
            offsets_.remove(Path);
            return status(0);
        }
        if (Kind == 11)
        {
            if (Path == "/blocked/denied") return status(3);
            const auto Handle = Path + '#' + B::number(++serial_);
            offsets_.insert(Handle, 0);
            return reply(102, str(Handle));
        }
        if (Kind == 12)
        {
            if (!offsets_.contains(Path)) return status(4);
            auto& Next = offsets_[Path];
            const auto Folder = Path.left(Path.lastIndexOf('#'));
            if (Folder == "/photos" || Folder.startsWith("/photos/") || Folder == "/cmp" || Folder == "/blocked" || Folder.startsWith("/srv/") || Folder == "/korean" || Folder == "/recheck") {
                if (Next++) return status(1);
                B Names;
                quint32 Count = 0;
                for (auto It = nodes_.cbegin(); It != nodes_.cend(); ++It) {
                    if (!It.key().startsWith(Folder + "/")) continue;
                    auto Name = It.key().mid(Folder.size() + 1);
                    if (Name.contains("/")) continue;
                    Names += str(Name) + str("-rw-r--r-- 1 " + It->owner_ + " staff 900 Aug 24 19:00 " + Name) + attr(It.key());
                    ++Count;
                }
                if (!Count) return status(1);
                return reply(104, word(Count) + Names);
            }
            const int Limit = Folder == "/benchmark" ? 100000 : Folder == "/many" ? 10000 : Folder == "/" || Folder.startsWith("/h1-") ? 257 : 0;
            if (Next >= Limit) {
                if (Next++ != Limit || Folder != "/") return status(1);
                B Entries;
                int Extra = 0;
                for (const auto &Key : nodes_.keys()) {
                    if (!Key.startsWith("/h1-") || Key.indexOf('/', 1) >= 0) continue;
                    Entries += str(Key.mid(1)) + str(Key.mid(1)) + attr(Key);
                    ++Extra;
                }
                return Extra ? reply(104, word(Extra) + Entries) : status(1);
            }
            int Count = std::min(64, Limit - Next);
            B Names = word(Count);
            while (Count--)
            {
                auto Name = Next == 256 ? B("link") : B("file") + B::number(Next);
                Names += str(Name) + str("-rw-r--r-- 1 owner staff 900 Aug 24 19:00 " + Name) + attr("/" + Name);
                ++Next;
            }
            return reply(104, Names);
        }
        if (Kind == 16 || Kind == 19)
            return reply(104, word(1) + str((Kind == 16 ? B("/") : B()) + nodes_[Path].data_) + str({}) + word(0));
        if (Kind == 3)
        {
            auto Flags = take(Body);
            if (Flags & 8)
            {
                if (Path.startsWith("/.group-ok-partial-2.") && Path.count('.') == 3) return status(3);
                if (Path.startsWith("/.denied"))
                    return status(3);
                if ((Flags & 32) && nodes_.contains(Path))
                    return status(4);
                if (Path.startsWith("/.group-limit-") && batchOpen_) {
                    printf("group-limit\n");
                    fflush(stdout);
                    return status(4);
                }
                if (Path.startsWith("/.group-")) ++batchOpen_;
                nodes_[Path] = Node{};
                if (take(Body) & 4)
                    nodes_[Path].mode_ = 0100000 | (take(Body) & 0755);
            }
            if (!nodes_.contains(Path) && !large(Path))
                return status(2);
            if (Path == "/.origin.hc-part" && (Flags & 1)) checkingOrigin_ = true;
            if (Path.startsWith("/group-") && ++batchReads_ == 3) {
                printf("group-read-3\n");
                fflush(stdout);
            }
            return reply(102, str(Path));
        }
        if (!nodes_.contains(Path) && !large(Path))
            return status(2);
        if (Kind == 7 && Path.startsWith("/.group-ok-partial-1.") && Path.count('.') == 3 && !disconnected_.contains(Path))
        {
            disconnected_.append(Path);
            return status(4);
        }
        if (Kind == 17 && space_ && (nodes_[Path].mode_ & 0170000) == 0120000)
        {
            const auto To = Path.left(Path.lastIndexOf('/') + 1) + nodes_[Path].data_;
            return nodes_.contains(To) ? reply(105, attr(To)) : status(2);
        }
        if (Kind == 7 || Kind == 8 || Kind == 17)
            return reply(105, attr(Path));
        if (Kind == 5)
        {
            if (Path.startsWith("/srv/www/app/")) QThread::msleep(Path.contains("/static/") ? 250 : 75);
            if (retry_ && Path == "/recheck/second" && !disconnected_.contains(Path)) {
                disconnected_.append(Path);
                drop_ = true;
                return {};
            }
            quint64 Offset = quint64(take(Body)) << 32;
            Offset += take(Body);
            auto N = take(Body);
            if (!large(Path))
            {
                auto &Bytes = nodes_[Path].data_;
                if (const auto Size = nodes_[Path].size_; Size && Bytes.isEmpty())
                    return Offset >= Size ? status(1) : reply(103, str(B(std::min<quint64>({N, 102400, Size - Offset}), 'z')));
                if (Path == "/.bounded.hc-part" && (replayed_ += std::min<quint32>(102400, N)) > 2097152)
                {
                    printf("too-many-bytes\n");
                    fflush(stdout);
                    return status(4);
                }
                if (retry_ && Path == "/bounded")
                {
                    if (disconnected_.contains(Path) && Offset < 64 * 1024 * 1024 &&
                        (downloadReplay_ += std::min<quint32>(102400, N)) > 2097152)
                    {
                        printf("too-many-bytes\n");
                        fflush(stdout);
                        return status(4);
                    }
                    if (Offset >= 64 * 1024 * 1024 && !disconnected_.contains(Path))
                    {
                        disconnected_ << Path;
                        drop_ = true;
                    }
                }
                if (retry_ && Path == "/download" && Offset >= 1048576 && !disconnected_.contains(Path))
                {
                    disconnected_ << Path;
                    drop_ = true;
                }
                if (Offset >= Bytes.size())
                    return status(1);
                return reply(103, str(Bytes.mid(Offset, std::min<quint32>(102400, N))));
            }
            if (Offset >= length(Path))
                return status(1);
            B Data(std::min<quint64>({N, 102400, length(Path) - Offset}), Qt::Uninitialized);
            auto P = Data.data();
            static const B Line = B("2026-12-24 10:58:10 INFO  request 200 /api/items 12ms").leftJustified(63) + '\n';
            for (qsizetype I = 0; I < Data.size(); ++I)
                P[I] = (Path == "/app.log" || Path == "/file-h2.txt") ? Line[(Offset + I) % 64] : char((Offset + I) % 251);
            return reply(103, str(Data));
        }
        return status(8);
    }
    void serve(ssh_channel C)
    {
        char Header[4];
        while (exact(C, Header, 4))
        {
            auto N = qFromBigEndian<quint32>(Header);
            if (!N || N > 1048576)
                return;
            B Packet(N, Qt::Uninitialized);
            if (!exact(C, Packet.data(), N))
                return;
            auto Response = answer(quint8(Packet[0]), Packet.mid(1));
            if (drop_)
                return;
            B Output = str(Response);
            // Return a full window of write confirmations in reverse request order.
            if (quint8(Packet[0]) == 6 && writes_++ < 16 && Packet.contains(".out."))
            {
                delayed_.prepend(Output);
                if (delayed_.size() < 16)
                    continue;
                Output = delayed_.join("");
                delayed_.clear();
            }
            if (ssh_channel_write(C, Output.constData(), uint32_t(Output.size())) != Output.size())
                return;
        }
    }
};
