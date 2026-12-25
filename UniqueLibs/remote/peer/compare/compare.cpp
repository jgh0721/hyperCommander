#include "stdafx.h"
#include "compare.hpp"

/// 고유 라이브러리
#include "UniqueLibs/storageProviders.hpp"

/// 공통 라이브러리
#include "commonLibs/remote/peer/compare/compare.hpp"
#include "commonLibs/remote/path/location.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QCoreApplication>
#include <QFileInfo>
#include <winioctl.h>
#include <QScopeGuard>
#include <atomic>
#include <chrono>
#include <mutex>

namespace hc::remote::peer
{
namespace
{
    // Resolve only canonical HC paths under a current grant. No executable, flags or native paths cross the wire.
    Path locate(const QString &Text, const QMap<int, QString> &Roots)
    {
        auto At = Parse(Text);
        if (!At || !At->nesting_.empty() || !Text.startsWith("hc://") || Uri(*At) != Text) throw policy::FileError(0);
        auto Name = QString::fromUtf8(QByteArray::fromPercentEncoding(Text.section('/', 3).toUtf8()));
        if (Name.size() == 2) Name += '/';
        Path File;
        qsizetype Longest = 0;
        for (auto It = Roots.cbegin(); It != Roots.cend(); ++It) {
            const auto Prefix = It->endsWith('/') ? *It : *It + '/';
            if (It->size() <= Longest || (!Name.startsWith(Prefix, Qt::CaseInsensitive) && Name.compare(*It, Qt::CaseInsensitive))) continue;
            Longest = It->size();
            File.root_ = It.key();
            File.segments_ = Name.mid(Prefix.size()).split('/', Qt::SkipEmptyParts);
        }
        if (!Longest || !Path::Parse(File.Fields())) throw policy::FileError(0);
        return File;
    }

    struct Item
    {
        Path at_;
        QString path_;
        quint64 size_;
        qint64 time_;
        quint32 attr_;
        QByteArray link_;
        bool denied_ = false;
        QCborArray Row() const
        {
            return {path_, qint64(size_), time_, qint64(attr_), crypto::Sha256::Hash(at_.expected_)};
        }
    };
    struct Digests { QByteArray raw_, text_; };

    struct Engine
    {
        policy::Authority &auth_;
        const Principal &who_;
        std::stop_token stop_;
        const Options::Publish &emit_;
        std::atomic_int hashes_{0}, scanned_{0}, done_{0}, total_{0};
        std::atomic_bool interrupted_{false};
        std::mutex publishLock_;
        std::chrono::steady_clock::time_point last_{};

        // Serialize access to the receiver's page counter. A result page never waits for a timer tick.
        void progress(QByteArray Page = {})
        {
            std::unique_lock Guard(publishLock_, std::defer_lock);
            if (Page.isEmpty()) {
                if (!Guard.try_lock() || std::chrono::steady_clock::now() - last_ < std::chrono::milliseconds(250)) return;
            } else Guard.lock();
            const auto Total = total_.load();
            QCborMap Data{{1, "fs.progress"}, {2, Total ? done_.load() : scanned_.load()}, {3, Total}, {4, hashes_.load()}};
            if (!Page.isEmpty()) Data.insert(5, Page);
            if (interrupted_ || stop_.stop_requested() || !auth_.Allows(who_, policy::Right::Read) || !emit_(std::move(Data)))
                throw policy::FileError(ERROR_OPERATION_ABORTED);
            last_ = std::chrono::steady_clock::now();
        }

        // A single blocking ReadFile or directory read can outlive the idle timeout.
        static void CALLBACK tick(PTP_CALLBACK_INSTANCE, void *Context, PTP_TIMER) noexcept
        {
            auto &Work = *static_cast<Engine *>(Context);
            try { Work.progress(); }
            catch (...) { Work.interrupted_ = true; }
        }

        using Tree = QMap<QString, Item>;

        void check(const policy::Resolved &Entry) const
        {
            if (interrupted_ || stop_.stop_requested() || Entry.stop_.stop_requested()) throw policy::FileError(ERROR_OPERATION_ABORTED);
        }

        Digests hash(const Path &File, bool Text)
        {
            DWORD Code{};
            const auto Entry = auth_.Resolve(who_, File, policy::Intent::Read, &Code);
            if (!Entry || Entry->directory_) throw policy::FileError(Code);
            QByteArray Buffer(MaxData, Qt::Uninitialized), Content;
            crypto::Sha256 Digest;
            for (;;) {
                check(*Entry);
                DWORD Got = 0;
                if (!ReadFile(Entry->object_, Buffer.data(), DWORD(Buffer.size()), &Got, nullptr)) throw policy::FileError(GetLastError());
                if (!Got) break;
                Digest.AddData(QByteArrayView(Buffer.constData(), Got));
                Text &= Content.size() + Got <= compare::TextLimit;
                if (Text) Content.append(Buffer.constData(), Got);
            }
            check(*Entry);
            QByteArray Revision;
            if (paths::identity(Entry->object_, &Revision, true) != Entry->id_ || Revision != Entry->revision_)
                throw policy::FileError(ERROR_REVISION_MISMATCH);
            ++hashes_;
            return {Digest.Result(), Text ? compare::TextDigest(Content) : QByteArray{}};
        }

        void scan(const Path &At, const QString &Prefix, Tree &Entries, int Depth)
        {
            if (Depth > 128) throw Error{storage::ErrorCategory::BudgetExceeded, "limit"};
            DWORD Code{};
            const auto Folder = auth_.Resolve(who_, At, policy::Intent::List, &Code);
            if (!Folder || !Folder->directory_) throw policy::FileError(Code);
            auto Cursor = storage::NativeDirectoryCursor(Folder->object_, {storage::LocatorKind::Local, Folder->actual_.toStdString()});
            if (!Cursor) throw policy::FileError(0);
            storage::OperationContext Context;
            Context.workerRead_ = true;
            Context.stopToken_ = stop_;
            for (;;) {
                check(*Folder);
                auto Page = Cursor->Next(256, Context).get();
                if (!Page.HasValue()) throw policy::FileError(0);
                for (const auto &Entry : Page.Value().entries_) {
                    check(*Folder);
                    const auto Name = QString::fromStdString(Entry.name_);
                    if (!paths::component(Name, true)) throw policy::FileError(0);
                    ++scanned_;
                    auto Child = At;
                    Child.expected_.clear();
                    Child.segments_.append(Name);
                    const auto Relative = Prefix + Name, Key = Relative.toCaseFolded();
                    if (Entries.size() >= 100000 || Entries.contains(Key)) throw Error{storage::ErrorCategory::BudgetExceeded, "limit"};
                    const bool Link = Entry.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT;
                    const auto Held = auth_.Resolve(who_, Child, Link ? policy::Intent::Link : policy::Intent::Inspect, &Code);
                    if (!Held && Code != ERROR_ACCESS_DENIED) throw policy::FileError(Code);
                    auto It = Entries.insert(Key, {Child, Relative, Entry.size_, Entry.modifiedUtcMs_, Entry.attributes_});
                    if (!Held) { It->denied_ = true; continue; }
                    check(*Held);
                    It->at_.expected_ = Held->Expected();
                    if (Link) {
                        DWORD Size = 0;
                        QByteArray Data(MAXIMUM_REPARSE_DATA_BUFFER_SIZE, Qt::Uninitialized);
                        if (DeviceIoControl(Held->object_, FSCTL_GET_REPARSE_POINT, nullptr, 0, Data.data(), DWORD(Data.size()), &Size, nullptr))
                            It->link_ = crypto::Sha256::Hash(QByteArrayView(Data.constData(), Size));
                        else It->denied_ = true;
                    } else if (Held->directory_) {
                        try { scan(It->at_, Relative + '/', Entries, Depth + 1); }
                        catch (const Error &Failure) {
                            if (Failure.native_ != ERROR_ACCESS_DENIED && Failure.code_ != "file.denied") throw;
                            It->denied_ = true;
                        }
                    }
                }
                if (Page.Value().end_) break;
            }
            check(*Folder);
        }

        QString relation(const Item *Left, const Item *Right, const QString &Level)
        {
            if ((Left && Left->denied_) || (Right && Right->denied_)) return "Error";
            if (!Left) return "RightOnly";
            if (!Right) return "LeftOnly";
            if ((Left->attr_ ^ Right->attr_) & FILE_ATTRIBUTE_DIRECTORY) return "TypeConflict";
            if (Left->path_ != Right->path_) return "NameDifferent";
            if ((Left->attr_ ^ Right->attr_) & FILE_ATTRIBUTE_REPARSE_POINT) return "TypeConflict";
            if (Left->attr_ & FILE_ATTRIBUTE_REPARSE_POINT) return Left->link_ == Right->link_ ? "Equal" : "Different";
            if (Left->attr_ & FILE_ATTRIBUTE_DIRECTORY) return "Equal";
            if (Level == "metadata") return Left->size_ == Right->size_ && Left->time_ == Right->time_ ? "Equal" : "Different";
            const bool Text = Level == "text";
            if (!Text && Left->size_ != Right->size_) return "Different";
            auto A = hash(Left->at_, Text), B = hash(Right->at_, Text);
            if (A.raw_ == B.raw_) return "Equal";
            return !A.text_.isEmpty() && A.text_ == B.text_ ? "Equivalent" : "Different";
        }

        QCborMap run(const Request &Request)
        {
            const auto &Args = Request.args_;
            const auto Left = Args.value(1).toString(), Right = Args.value(2).toString(), Level = Args.value(3).toString();
            if (!Request.operationId_.isEmpty() || Args.size() != 3 || Request.generation_ != who_.generation_ ||
                !QStringList{"text", "bytes", "metadata"}.contains(Level) || !auth_.Allows(who_, policy::Right::Read))
                throw policy::FileError(0);
            auto Timer = CreateThreadpoolTimer(tick, this, nullptr);
            if (!Timer) throw policy::FileError(GetLastError());
            const auto Close = qScopeGuard([&] {
                SetThreadpoolTimer(Timer, nullptr, 0, 0);
                WaitForThreadpoolTimerCallbacks(Timer, TRUE);
                CloseThreadpoolTimer(Timer);
            });
            constexpr DWORD Period = 500;
            FILETIME Due{DWORD(-LONG(Period * 10000)), MAXDWORD};
            SetThreadpoolTimer(Timer, &Due, Period, 0);
            const auto Roots = auth_.Locations(who_);
            if (Level == "text" && Args.value(2).isByteArray()) {
                auto File = locate(Left, Roots);
                DWORD Code{};
                auto Bound = auth_.Resolve(who_, File, policy::Intent::Inspect, &Code);
                if (!Bound || Bound->directory_) throw policy::FileError(Code);
                File.expected_ = Bound->Expected();
                if (crypto::Sha256::Hash(File.expected_).toHex() != Args.value(2).toByteArray()) throw policy::FileError(ERROR_REVISION_MISMATCH);
                auto Data = hash(File, true);
                check(*Bound);
                return {{1, Data.raw_}, {2, Data.text_}};
            }
            if (Left.section('/', 2, 2) != Right.section('/', 2, 2)) throw policy::FileError(0);
            Tree A, B;
            scan(locate(Left, Roots), {}, A, 0);
            scan(locate(Right, Roots), {}, B, 0);
            auto Total = int(A.size() + B.size());
            for (auto It = A.cbegin(); It != A.cend(); ++It) if (B.contains(It.key())) --Total;
            total_ = Total;
            if (Total > 100000) throw Error{storage::ErrorCategory::BudgetExceeded, "limit"};
            QCborArray Rows;
            qsizetype Bytes = 0;
            auto I = A.cbegin(), J = B.cbegin();
            while (I != A.cend() || J != B.cend()) {
                if (interrupted_ || stop_.stop_requested() || !auth_.Allows(who_, policy::Right::Read)) throw policy::FileError(0);
                const auto HasLeft = J == B.cend() || (I != A.cend() && I.key() <= J.key());
                const auto HasRight = I == A.cend() || (J != B.cend() && J.key() <= I.key());
                QString Status;
                try { Status = relation(HasLeft ? &I.value() : nullptr, HasRight ? &J.value() : nullptr, Level); }
                catch (const Error &Failure) {
                    if (Failure.native_ != ERROR_ACCESS_DENIED && Failure.code_ != "file.denied") throw;
                    Status = "Error";
                }
                QCborArray Row{Status, HasLeft ? I->Row() : QCborArray{}, HasRight ? J->Row() : QCborArray{}};
                const auto Size = QCborValue(Row).toCbor().size();
                if (Size > MaxBody / 2) throw Error{storage::ErrorCategory::BudgetExceeded, "limit"};
                if (Rows.size() >= 256 || Bytes + Size > MaxBody / 2) {
                    progress(qCompress(QCborValue(Rows).toCbor(), 1));
                    Rows = {};
                    Bytes = 0;
                }
                Rows.append(Row);
                Bytes += Size;
                ++done_;
                if (HasLeft) ++I;
                if (HasRight) ++J;
            }
            auto Packed = qCompress(QCborValue(Rows).toCbor(), 1);
            if (Packed.size() > MaxBody - 4096) throw Error{storage::ErrorCategory::BudgetExceeded, "limit"};
            if (interrupted_ || stop_.stop_requested() || !auth_.Allows(who_, policy::Right::Read)) throw policy::FileError(0);
            return {{1, Packed}, {2, hashes_.load()}, {3, done_.load()}};
        }
    };
}

bool EnableCompare(Options &Config, Lookup Find)
{
#if HC_PEER_BROWSE_FIXTURE
    const QString Image = "hc_remote_10b_tests.exe";
#elif HC_REMOTE_SIGNED
    const QString Image = "HyperCommander.exe";
#else
    const QString Image;
#endif
    // The engine is linked into the verified image. There is no child executable or argument parser.
    if (Image.isEmpty() || !Find || !Config.execute_ ||
        QFileInfo(QCoreApplication::applicationFilePath()).fileName().compare(Image, Qt::CaseInsensitive) ||
        !TrustedFile(QCoreApplication::applicationDirPath(), Image)) return false;
    Config.features_ << "compare";
    Config.execute_ = [Find = std::move(Find), Previous = Config.execute_](const Principal &Who, const QString &Channel,
        const Frame &Message, std::stop_token Stop, const Options::Publish &Emit) {
        auto R = Message.kind_ == Kind::Request ? Request::Parse(Message.Fields()) : std::nullopt;
        if (!R || R->op_ != "compare") return Previous(Who, Channel, Message, Stop, Emit);
        try {
            auto Auth = Find(Who);
            if (!Auth) throw policy::FileError(0);
            Engine Work{*Auth, Who, Stop, Emit};
            return Frame{Kind::Response, Message.request_, 0, 0, Encode(Work.run(*R))};
        } catch (const Error &Failure) {
            return Frame{Kind::Error, Message.request_, 0, 0, Encode(Failure.Fields())};
        }
    };
    return true;
}
}
