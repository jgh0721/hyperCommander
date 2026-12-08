#include "stdafx.h"
#include "sdk3.hpp"
#include "service/indexedPath.hpp"
#include <QScopeGuard>
#include <QFileInfo>
#include <AclAPI.h>
#include <sddl.h>

namespace hc::index::compat
{
    namespace
    {
        constexpr quint32 MaxRequest = 128 * 1024, MaxReply = 32 * 1024 * 1024;
        struct Reader {
            QByteArrayView data_;
            bool good_ = true;
            template<class T> T take()
            {
                T Value{};
                if (!wire::Take(data_, Value)) good_ = false;
                return Value;
            }
            quint64 vlq()
            {
                const auto Byte = take<quint8>();
                if (Byte != UINT8_MAX) return Byte;
                const auto Word = take<quint16>();
                return Word != UINT16_MAX ? 255ull + Word : 65790ull + take<quint32>();
            }
            QString text()
            {
                const auto Length = vlq();
                if (Length > quint64(data_.size()) || Length > 16384) { good_ = false; return {}; }
                auto S = QString::fromUtf8(data_.first(Length));
                data_ = data_.sliced(Length);
                if (S.contains(QChar::Null)) good_ = false;
                return S;
            }
        };
        void PutVlq(QByteArray& Out, quint64 N)
        {
            if (N < UINT8_MAX) { wire::Append(Out, quint8(N)); return; }
            wire::Append(Out, quint8(UINT8_MAX)); N -= UINT8_MAX;
            if (N < UINT16_MAX) { wire::Append(Out, quint16(N)); return; }
            wire::Append(Out, quint16(UINT16_MAX)); wire::Append(Out, quint32(N - UINT16_MAX));
        }
        struct Property { quint32 id_, flags_; };
        quint8 Type(quint32 Id)
        {
            switch (Id) {
            case 0: case 1: case 3: case 240: return 8;
            case 2: case 5: return 5;
            case 8: return 3;
            default: return 0;
            }
        }
        void PutProperty(QByteArray& Out, const SearchRow& Row, Property P)
        {
            const auto Kind = Type(P.id_);
            const auto Number = P.id_ == 2 ? Row.size_ : P.id_ == 5 ? Row.modified_ : Row.attributes_;
            if (Kind == 8 || (P.flags_ & 3)) {
                QString Text;
                switch (P.id_) {
                case 0: Text = order::Leaf(Row.path_).toString(); break;
                case 1: Text = QDir::toNativeSeparators(order::Directory(Row.path_).toString()); break;
                case 3: Text = ResultSnapshot::Extension(Row); break;
                case 240: Text = QDir::toNativeSeparators(Row.path_); break;
                default: if (Kind) Text = QString::number(Number); break;
                }
                const auto Value = Text.toUtf8(); PutVlq(Out, Value.size()); Out += Value;
            } else if (Kind == 5) wire::Append(Out, quint64(Number));
            else if (Kind == 3) wire::Append(Out, quint32(Number));
        }
        struct Connection { ResultSnapshot snapshot_; QByteArray key_; };
        quint32 Search(IndexCatalog& Catalog, Connection& C, quint32 Cmd, const QByteArray& Input, QByteArray& Out,
            const std::shared_ptr<service::QueryAccess>& Caller, const std::atomic_bool& Stop)
        {
            Reader R{Input};
            const auto Flags = R.take<quint32>();
            const auto Text = R.text();
            const auto Wide = Flags & 0x4000;
            const auto Offset = Wide ? R.take<quint64>() : R.take<quint32>();
            const auto Count = Wide ? R.take<quint64>() : R.take<quint32>();
            Sort S;
            const auto SortStart = R.data_.size();
            const auto Sorts = R.vlq();
            if (!R.good_ || Sorts > 32) return 400;
            for (quint64 I = 0; I < Sorts; ++I) {
                const auto Id = R.take<quint32>(), Options = R.take<quint32>();
                if (!I && Type(Id)) { S.property_ = Id == 240 ? 1 : Id; S.descending_ = Options & 1; }
            }
            const auto Group = (Flags >> 9) & 3;
            S.foldersFirst_ = Group == 1 || (!Group && !S.descending_) || (Group == 3 && S.descending_);
            S.mixed_ = Flags & 0x2000;
            QByteArray Key;
            wire::Append(Key, quint32(Flags & ~0xc000u));
            wire::AppendText(Key, Text);
            Key += QByteArrayView(Input).sliced(Input.size() - SortStart, SortStart - R.data_.size());
            const auto Properties = R.vlq();
            if (!R.good_ || Properties > 64) return 400;
            std::vector<Property> Props;
            for (quint64 I = 0; I < Properties; ++I) Props.push_back({R.take<quint32>(), R.take<quint32>()});
            if (!R.good_ || !R.data_.empty()) return 400;
            if (Cmd != 22 || Key != C.key_) {
                C.key_.clear();
                if (!C.snapshot_.Build(Catalog, Text, Flags, S, Stop, Caller)) return 400;
                C.key_ = std::move(Key);
            } else if (Caller && !C.snapshot_.VisibleTo(Caller, Stop)) {
                C = {}; return 409;
            }
            const auto Total = C.snapshot_.Total();
            const auto Rows = std::min(Count, Total - std::min(Total, Offset));
            if (Rows && !C.snapshot_.PreparePage(Offset + Rows, Stop)) return 503;
            const auto Size = [&](quint64 N) { if (Wide) wire::Append(Out, N); else wire::Append(Out, quint32(N)); };
            wire::Append(Out, quint32(Flags & ~0x800u));
            Size(C.snapshot_.Folders()); Size(Total - C.snapshot_.Folders()); Size(Offset); Size(Rows);
            PutVlq(Out, 1); wire::Append(Out, S.property_); wire::Append(Out, quint32(S.descending_));
            PutVlq(Out, Props.size());
            for (const auto P : Props) { wire::Append(Out, P.id_); wire::Append(Out, P.flags_); wire::Append(Out, Type(P.id_)); }
            for (quint64 I = 0; I < Rows; ++I) {
                if (Stop) return 503;
                const auto Row = C.snapshot_.Row(Offset + I);
                Out.append(char(bool(Row.attributes_ & FILE_ATTRIBUTE_DIRECTORY)));
                for (const auto P : Props) {
                    PutProperty(Out, Row, P);
                    if (Out.size() > MaxReply) return 413;
                }
            }
            return 200;
        }
    }

    bool Sdk3::Start(const QString& Instance)
    {
        stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!stopEvent_) return false;
        auto Name = QStringLiteral("\\\\.\\pipe\\Everything IPC");
        if (!Instance.isEmpty()) Name += " (" + Instance + ')';
        PSECURITY_DESCRIPTOR Initial = nullptr;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;OW)", SDDL_REVISION_1, &Initial, nullptr)) return false;
        const auto Free = qScopeGuard([&] { LocalFree(Initial); });
        SECURITY_ATTRIBUTES Attrs{sizeof(Attrs), Initial, FALSE};
        // Unmodified SDK3 opens with GENERIC_WRITE (includes FILE_CREATE_PIPE_INSTANCE).
        // Reserve every instance before allowing interactive clients. Reuse the same handles on disconnect.
        const DWORD Instances = service_ ? 16 : 8;
        for (DWORD I = 0; I < Instances; ++I) {
            const auto Pipe = CreateNamedPipeW(reinterpret_cast<LPCWSTR>(Name.utf16()),
                PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | WRITE_DAC | (I ? 0 : FILE_FLAG_FIRST_PIPE_INSTANCE),
                PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, Instances, 65536, 65536, 0, &Attrs);
            if (Pipe == INVALID_HANDLE_VALUE) return false;
            pipes_.push_back(Pipe);
        }
        if (service_) {
            PSECURITY_DESCRIPTOR SD = nullptr;
            if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;IU)", SDDL_REVISION_1, &SD, nullptr)) return false;
            const auto Release = qScopeGuard([&] { LocalFree(SD); });
            for (auto Pipe : pipes_) if (!SetKernelObjectSecurity(Pipe, DACL_SECURITY_INFORMATION, SD)) return false;
        }
        for (const auto Pipe : pipes_) threads_.emplace_back([this, Pipe] { run(Pipe); });
        return true;
    }
    Sdk3::~Sdk3()
    {
        stop_ = true;
        if (stopEvent_) SetEvent(stopEvent_);
        for (auto& T : threads_) T.join();
        for (const auto P : pipes_) CloseHandle(P);
        if (stopEvent_) CloseHandle(stopEvent_);
    }

    bool Sdk3::transfer(HANDLE Pipe, char* Buffer, quint32 Size, bool Write)
    {
        OVERLAPPED Op{};
        Op.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!Op.hEvent) return false;
        const auto Close = qScopeGuard([&] { CloseHandle(Op.hEvent); });
        while (Size && !stop_) {
            ResetEvent(Op.hEvent);
            DWORD Done = 0;
            const bool Ok = Write ? WriteFile(Pipe, Buffer, Size, &Done, &Op) : ReadFile(Pipe, Buffer, Size, &Done, &Op);
            if (!Ok) {
                if (GetLastError() != ERROR_IO_PENDING) return false;
                const HANDLE Events[]{Op.hEvent, stopEvent_};
                if (WaitForMultipleObjects(2, Events, FALSE, 60000) != WAIT_OBJECT_0) CancelIoEx(Pipe, &Op);
                if (!GetOverlappedResult(Pipe, &Op, &Done, TRUE)) return false;
            }
            if (!Done || Done > Size) return false;
            Buffer += Done; Size -= Done;
        }
        return Size == 0;
    }

    void Sdk3::run(HANDLE Pipe)
    {
        OVERLAPPED Connect{};
        Connect.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!Connect.hEvent) return;
        const auto Close = qScopeGuard([&] { CloseHandle(Connect.hEvent); });
        while (!stop_) {
            ResetEvent(Connect.hEvent);
            if (!ConnectNamedPipe(Pipe, &Connect)) {
                const auto Error = GetLastError();
                if (Error == ERROR_IO_PENDING) {
                    const HANDLE Events[]{Connect.hEvent, stopEvent_};
                    if (WaitForMultipleObjects(2, Events, FALSE, INFINITE) != WAIT_OBJECT_0) CancelIoEx(Pipe, &Connect);
                    DWORD Ignored = 0;
                    if (!GetOverlappedResult(Pipe, &Connect, &Ignored, TRUE)) { DisconnectNamedPipe(Pipe); continue; }
                } else if (Error != ERROR_PIPE_CONNECTED) { DisconnectNamedPipe(Pipe); continue; }
            }
            const auto Account = service_ ? quota_.Acquire(Pipe, 4) : QByteArray{};
            if (service_ && Account.isEmpty()) { DisconnectNamedPipe(Pipe); continue; }
            const auto Release = qScopeGuard([&] { quota_.Release(Account); });
            Connection C;
            while (!stop_) {
                quint32 Header[2]{};
                if (!transfer(Pipe, reinterpret_cast<char*>(Header), 8, false) || Header[1] > MaxRequest) break;
                QByteArray Input(Header[1], Qt::Uninitialized), Output;
                if (!transfer(Pipe, Input.data(), Header[1], false)) break;
                quint32 Code = 200;
                const auto Cmd = Header[0];
                if (Cmd <= 5 || Cmd == 8 || Cmd == 14) {
                    constexpr quint32 Version[]{1, 1, 5, 0, 1400, 2};
                    wire::Append(Output, Cmd <= 5 ? Version[Cmd] : quint32(Cmd == 8));
                } else if (Cmd == 7 || Cmd == 22 || Cmd == 18 || Cmd == 19) {
                    const auto Caller = service_ ? service::QueryAccess::Capture(Pipe) : nullptr;
                    if (service_ && !Caller) Code = 403;
                    else if (Cmd == 7 || Cmd == 22) Code = Search(catalog_, C, Cmd, Input, Output, Caller, stop_);
                    else {
                        while (Input.endsWith('\0')) Input.chop(1);
                        const auto Path = QDir::cleanPath(QDir::fromNativeSeparators(QString::fromUtf8(Input)));
                        if (Path.size() < 3 || !Path[0].isLetter() || Path[1] != ':' || Path[2] != '/' || Path.contains(QChar::Null)) Code = 404;
                        else if (const auto Value = IndexedPathValue(catalog_, Path, Cmd == 19, Caller, stop_)) {
                            if (Cmd == 19) wire::Append(Output, quint32(*Value));
                            else wire::Append(Output, *Value);
                        } else Code = 404;
                    }
                } else Code = 501;
                if (Code != 200) Output.clear();
                quint32 Reply[]{Code, quint32(Output.size())};
                if (!transfer(Pipe, reinterpret_cast<char*>(Reply), 8, true) || !transfer(Pipe, Output.data(), Reply[1], true)) break;
            }
            DisconnectNamedPipe(Pipe);
        }
    }
}
