#include "stdafx.h"
#include "edit.hpp"
#include "../view/source.hpp"

/// 고유 라이브러리
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "UniqueLibs/storageProviders.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QScopeGuard>
#include <QTemporaryFile>
#include <QUuid>
#include <mutex>

namespace hc::remote::peer
{
namespace
{
using namespace view;
constexpr qint64 Maximum = 5LL << 30;
constexpr int Block = 512 * 1024;

struct Part
{
    qint64 offset_, removed_;
    QByteArray bytes_;
};

// A large insertion is uploaded in sequence. Only the final request may
// publish anything. Closing the SSH session discards unfinished insertions.
struct Upload
{
    QByteArray before_, after_, version_;
    qint64 offset_, removed_, length_;
    QTemporaryFile bytes_;
};

struct Editor
{
    std::mutex mutex_;
    QHash<QByteArray, std::shared_ptr<Upload>> uploads_;

    void Drop(const QByteArray& Session)
    {
        std::lock_guard Guard(mutex_);
        for (auto I = uploads_.begin(); I != uploads_.end();) {
            if (I.key().startsWith(Session)) I = uploads_.erase(I);
            else ++I;
        }
    }

    Frame Apply(policy::Authority& Auth, const Principal& Who, const QCborMap& M, quint64 Id,
        std::stop_token Stop, const Options::Publish& Emit)
    {
        auto Invalid = Fail(Id, "file.range", ErrorCategory::InvalidRequest);
        auto Io = [&](DWORD Code) {
            return Frame{Kind::Error, Id, 0, 0, Encode(policy::FileError(Code).Fields())};
        };
        const auto Before = M.value(3).toByteArray(), After = M.value(6).toByteArray();
        auto Total = M.value(5).toInteger(-1);
        auto Parts = M.value(4).toArray();
        if (Before.size() != 32 || After.size() != 32 || Total < 0 || Total > Maximum || Parts.isEmpty() || Parts.size() > 4096)
            return Invalid;
        auto At = Locate(M.value(1).toString(), Auth.Locations(Who));
        if (!At || !Auth.Allows(Who, policy::Right::Manage)) return Fail(Id);
        DWORD Code{};
        // Check write access on the actual object. Pin the same identity for reading
        // without following a replacement link or permitting another writer.
        auto Permission = Auth.Resolve(Who, *At, policy::Intent::Write, &Code);
        if (!Permission || Permission->directory_) return Io(Code);
        auto Version = Permission->Expected();
        Permission.reset();
        auto File = Auth.Resolve(Who, *At, policy::Intent::Pin, &Code);
        if (!File || File->directory_ || File->held_.empty() || File->object_ != File->held_.back().value_) return Io(Code);
        if (Version != File->Expected()) return Changed(Id);
        FILE_BASIC_INFO Old{};
        LARGE_INTEGER Size{};
        if (!GetFileSizeEx(File->object_, &Size) || !GetFileInformationByHandleEx(File->object_, FileBasicInfo, &Old, sizeof Old))
            return Io(GetLastError());
        if (Old.FileAttributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_REPARSE_POINT)) return Fail(Id);
        if (Size.QuadPart < 0 || Size.QuadPart > Maximum) return Invalid;
        Source Original{*File, Stop, Size.QuadPart};
        const auto Length = M.value(9).toInteger(-1);
        const bool Chunked = M.contains(7);
        if (Chunked && (Length <= Block || Length > Maximum || Parts.size() != 1)) return Invalid;
        QList<Part> Changes;
        qint64 End = 0, NewSize = Original.size_;
        for (auto Value : Parts) {
            auto P = Value.toMap();
            auto Offset = P.value(1).toInteger(-1), Removed = P.value(2).toInteger(-1);
            auto Added = P.value(3).toByteArray();
            if (Offset < End || Removed < 0 || Offset > Original.size_ || Removed > Original.size_ - Offset
                || !P.value(3).isByteArray() || Added.size() > Block || (Removed == 0 && Added.isEmpty())) return Invalid;
            End = Offset + Removed;
            NewSize += (Chunked ? Length : Added.size()) - Removed;
            Changes.append({Offset, Removed, Added});
        }
        if (Total != NewSize || !Original.Active()) return Invalid;
        std::shared_ptr<Upload> Extra;
        if (Chunked) {
            const auto Ticket = M.value(7).toByteArray();
            auto Pos = M.value(8).toInteger(-1);
            auto& Change = Changes.front();
            if (Ticket.size() != 16 || Pos < 0 || Change.bytes_.isEmpty() || Pos > Length - Change.bytes_.size()) return Invalid;
            auto Key = Who.session_ + Ticket;
            {
                std::lock_guard Lock(mutex_);
                Extra = uploads_.take(Key);
                if (!Extra && (Pos || uploads_.size() >= 4)) return Invalid;
            }
            if (!Extra) {
                Extra = std::make_shared<Upload>();
                Extra->before_ = Before;
                Extra->after_ = After;
                Extra->offset_ = Change.offset_;
                Extra->removed_ = Change.removed_;
                Extra->version_ = Version;
                Extra->length_ = Length;
                if (!Extra->bytes_.open()) return Io(ERROR_DISK_FULL);
            }
            if (Extra->version_ != Version || Extra->before_ != Before || Extra->after_ != After
                || Extra->offset_ != Change.offset_ || Extra->removed_ != Change.removed_ || Extra->length_ != Length
                || Extra->bytes_.pos() != Pos) return Changed(Id);
            if (Extra->bytes_.write(Change.bytes_) != Change.bytes_.size()) return Io(ERROR_DISK_FULL);
            if (Extra->bytes_.pos() < Length) {
                if (!Original.Active()) return Fail(Id);
                std::lock_guard Lock(mutex_);
                if (uploads_.size() >= 4 || uploads_.contains(Key)) return Invalid;
                uploads_.insert(Key, Extra);
                return {Kind::Response, Id, 0, 0, Encode({{2, Extra->bytes_.pos()}})};
            }
            if (!Extra->bytes_.seek(0)) return Io(ERROR_READ_FAULT);
        }
        auto Stage = paths::relative(File->parent_, QUuid::createUuid().toString(QUuid::WithoutBraces) + ".hc-part",
            FILE_READ_DATA | FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES | DELETE | WRITE_DAC, false, true, nullptr, true, false, false, &Code);
        if (!Stage) return Io(Code);
        auto Cleanup = qScopeGuard([&] {
            FILE_DISPOSITION_INFO Remove{TRUE};
            SetFileInformationByHandle(Stage.value_, FileDispositionInfo, &Remove, sizeof Remove);
        });
        crypto::Sha256 Input, Output;
        auto Write = [&](QByteArrayView Data) {
            DWORD Done{};
            if (!Original.Active() || !WriteFile(Stage.value_, Data.data(), DWORD(Data.size()), &Done, nullptr) || Done != Data.size())
                return false;
            Output.AddData(Data);
            return true;
        };
        qint64 Position = 0;
        auto Copy = [&](qint64 Until, bool Keep) {
            QByteArray Buffer;
            while (Position < Until) {
                Buffer.resize(std::min<qint64>(Block, Until - Position));
                if (!Original.Read(Position, Buffer)) return false;
                Input.AddData(Buffer);
                if (Keep && !Write(Buffer)) return false;
                Position += Buffer.size();
                if (!(Position % (32 << 20)) && !Emit({{1, "fs.progress"}})) return false;
            }
            return true;
        };
        for (const auto& Change : Changes) {
            if (!Copy(Change.offset_, true) || !Copy(Change.offset_ + Change.removed_, false)) return Io(ERROR_READ_FAULT);
            if (!Extra) {
                if (!Change.bytes_.isEmpty() && !Write(Change.bytes_)) return Io(ERROR_WRITE_FAULT);
            } else {
                while (Extra->bytes_.pos() < Length) {
                    auto Data = Extra->bytes_.read(Block);
                    if (Data.isEmpty() || !Write(Data)) return Io(ERROR_WRITE_FAULT);
                }
            }
        }
        if (!Copy(Original.size_, true)) return Io(ERROR_READ_FAULT);
        if (Input.Result() != Before || !Original.Current()) return Changed(Id);
        if (Output.Result() != After) return Invalid;
        if (!FlushFileBuffers(Stage.value_)) return Io(GetLastError());
        LARGE_INTEGER Zero{}, Actual{};
        if (!GetFileSizeEx(Stage.value_, &Actual) || Actual.QuadPart != Total
            || !SetFilePointerEx(Stage.value_, Zero, nullptr, FILE_BEGIN)) return Invalid;
        crypto::Sha256 Verified;
        QByteArray Buffer;
        for (qint64 Pos = 0; Pos < Total; Pos += Buffer.size()) {
            Buffer.resize(std::min<qint64>(Block, Total - Pos));
            DWORD Got{};
            if (!Original.Active() || !ReadFile(Stage.value_, Buffer.data(), DWORD(Buffer.size()), &Got, nullptr) || Got != Buffer.size())
                return Io(ERROR_READ_FAULT);
            Verified.AddData(Buffer);
        }
        if (Verified.Result() != After) return Invalid;
        // Use the same ACL and alternate stream copy as a native replacement.
        auto PathName = File->actual_;
        if (PathName.startsWith("\\\\?\\")) PathName.remove(0, 4);
        const auto KindLocal = storage::LocatorKind::Local;
        auto Reader = storage::MakeNativeReadProvider(KindLocal);
        auto Writer = storage::MakeNativeWritableStorage(KindLocal, Reader);
        storage::OperationContext C;
        std::stop_source Cancel;
        std::stop_callback User(Stop, [&] { Cancel.request_stop(); });
        std::stop_callback Revoked(File->stop_, [&] { Cancel.request_stop(); });
        C.stopToken_ = Cancel.get_token();
        auto Entry = Writer->Inspect({KindLocal, PathName.toStdString()}, C);
        if (!Entry.HasValue() || !Entry.Value()) return Fail(Id);
        auto Copied = storage::CopyNativeReplacementExtras(*Entry.Value(), Stage.value_, C, [&] { return Original.Active(); });
        if (!Copied.HasValue()) return Fail(Id);
        FILE_BASIC_INFO Metadata{};
        Metadata.CreationTime = Old.CreationTime;
        Metadata.FileAttributes = Old.FileAttributes & (FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
        if (!Metadata.FileAttributes) Metadata.FileAttributes = FILE_ATTRIBUTE_NORMAL;
        if (!SetFileInformationByHandle(Stage.value_, FileBasicInfo, &Metadata, sizeof Metadata)) return Io(GetLastError());
        if (!Original.Current()) return Changed(Id);
        auto Name = File->actual_;
        QByteArray Bytes(sizeof(FILE_RENAME_INFO) + Name.size() * 2, 0);
        auto Info = reinterpret_cast<FILE_RENAME_INFO*>(Bytes.data());
        Info->ReplaceIfExists = TRUE;
        Info->FileNameLength = DWORD(Name.size() * 2);
        memcpy(Info->FileName, Name.utf16(), Info->FileNameLength);
        if (!Original.Active()) return Fail(Id);
        File->held_.pop_back();
        if (!SetFileInformationByHandle(Stage.value_, FileRenameInfo, Info, DWORD(Bytes.size()))) return Io(GetLastError());
        Cleanup.dismiss();
        return {Kind::Response, Id, 0, 0, Encode({{1, After}})};
    }
};
}

void EnableEdit(Options& Config, ViewAuthority Find)
{
    auto State = std::make_shared<Editor>();
    Config.features_ << "edit.patch";
    Config.execute_ = [State, Find = std::move(Find), Previous = Config.execute_](const Principal& Who, const QString& Channel,
        const Frame& F, std::stop_token Stop, const Options::Publish& Emit) {
        auto R = F.kind_ == Kind::Request ? Request::Parse(F.Fields()) : std::nullopt;
        if (!R || R->op_ != "edit.patch") return Previous ? Previous(Who, Channel, F, Stop, Emit) : Fail(F.request_);
        auto Auth = Find(Who);
        if (!Auth || R->operationId_.isEmpty()) return Fail(F.request_);
        return State->Apply(*Auth, Who, R->args_, F.request_, Stop, Emit);
    };
    Config.closed_ = [State, Previous = Config.closed_](const Principal& Who) {
        State->Drop(Who.session_);
        if (Previous) Previous(Who);
    };
}
}
