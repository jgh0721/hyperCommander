#pragma once

/// 모듈
#include "../browse/browse.hpp"
/// 고유 라이브러리
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include "UniqueLibs/document/rst/sphinxBuilders.hpp"
#include "UniqueLibs/remote/conpty/conPty.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QUuid>
#include <QDir>
#include <optional>

namespace hc::remote::peer
{
// Ordinary-token sessions only. A detached console belongs to the same
// registration and generation until ConPTY expires its output window.
class Shells final
{
    struct Entry
    {
        explicit Entry(conpty::Commands Allowed) : session_(std::move(Allowed)) {}
        Principal owner_;
        std::stop_token revoked_;
        conpty::Session session_;
        // The reader has seen the end, so the entry may make room.
        bool delivered_ = false;
    };
    struct Wake
    {
        HANDLE event_;
        void operator()() const { SetEvent(event_); }
    };
    // A read that waits for output holds no receiver worker.
    struct Reader
    {
        quint64 request_ = 0;
        QByteArray session_;
        std::stop_token stop_;
        QDeadlineTimer due_;
        Options::Finish finish_;
        std::optional<std::stop_callback<Wake>> cancel_;
    };
    struct Result
    {
        QCborMap fields_;
        QString code_;
    };
    Handle wake_{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    std::mutex mutex_;
    QHash<QString, std::shared_ptr<Entry>> sessions_;
    QHash<QString, std::shared_ptr<Reader>> readers_;
    std::jthread thread_;

    static Frame failure(quint64 Request, const QString& Code)
    {
        auto E = policy::FileError(0);
        if (Code == "cancel") E = Error{storage::ErrorCategory::Cancelled, Code};
        else if (!Code.isEmpty()) E = Error{storage::ErrorCategory::Unavailable, Code};
        return {Kind::Error, Request, 0, 0, Encode(E.Fields())};
    }

    // Closing joins the console threads. The caller drops the entries after it releases the lock.
    QList<std::shared_ptr<Entry>> prune()
    {
        QList<std::shared_ptr<Entry>> Gone;
        for (auto I = sessions_.begin(); I != sessions_.end();) {
            if (!(*I)->revoked_.stop_requested() && !(*I)->session_.Expired()) { ++I; continue; }
            Gone.append(*I);
            I = sessions_.erase(I);
        }
        return Gone;
    }

    bool room(QList<std::shared_ptr<Entry>>& Gone)
    {
        int Live = 0;
        for (auto I = sessions_.begin(); I != sessions_.end();) {
            if (!(*I)->session_.Finished()) ++Live;
            else if ((*I)->delivered_) {
                Gone.append(*I);
                I = sessions_.erase(I);
                continue;
            }
            ++I;
        }
        return Live < 16;
    }

    std::shared_ptr<Entry> find(const Principal& Who, const QString& Id) const
    {
        auto E = sessions_.value(Id);
        return E && E->owner_.peer_ == Who.peer_ && E->owner_.key_ == Who.key_ && E->owner_.generation_ == Who.generation_ ? E : nullptr;
    }

    static bool absolute(const QString& Folder)
    {
        return Folder.size() > 2 && Folder[1] == ':' && Folder[2] == '/' && !Folder.contains(QChar::Null);
    }

    // The caller names a project, a builder and an output folder. The command line is made here.
    static conpty::Commands sphinx(const QCborMap& M, QString& Code)
    {
        const auto Builder = M.value(3).toString().trimmed(), Folder = M.value(4).toString(), Output = M.value(8).toString();
        if (!rst::isValidSphinxBuilderName(Builder) || !absolute(Folder) || !absolute(Output)) return {};
        const auto Exists = [](const QString& File) { return QFileInfo(File).isFile(); };
        Code = "build.project";
        if (!Exists(Folder + "/conf.py")) return {};
        // The same environment as a build in the HyperEditor of this PC. It is never set up from another PC.
        const auto Set = qEnvironmentVariable("HC_RST_RUNTIME_DIR");
        const auto Runtime = QDir::cleanPath(Set.isEmpty() ? defaults::edit::RstRuntimeDirectory() : Set);
        const auto Python = Runtime + "/.venv/Scripts/python.exe";
        Code = "build.python";
        if (!Exists(Runtime + "/ready.marker") || !Exists(Python)) return {};
        Code = "build.output";
        if (!QDir().mkpath(Output)) return {};
        const auto Mode = rst::isSphinxMakeModeTarget(Builder) ? "-M" : "-b";
        return {{Builder, {Python, {"-X", "utf8", "-m", "sphinx", Mode, Builder, Folder, Output},
            {{"PYTHONUNBUFFERED", "1"}, {"NO_COLOR", "1"}}, true}}};
    }

    Result open(const Principal& Who, const QCborMap& M, policy::Authority& Auth, std::stop_token Stop, bool Build)
    {
        QList<std::shared_ptr<Entry>> Gone;
        {
            std::lock_guard Guard(mutex_);
            Gone = prune();
            if (!room(Gone)) return {{}, "shell.limit"};
        }
        if (!conpty::Session::OrdinaryUser()) return {{}, "shell.elevated"};
        auto Root = Auth.Locations(Who);
        if (Root.isEmpty()) return {};
        auto Check = Auth.Resolve(Who, Path{Root.firstKey()}, policy::Intent::Inspect);
        if (!Check) return {};
        QString Refused;
        auto Allowed = Build ? sphinx(M, Refused) : conpty::Builtins();
        if (Allowed.isEmpty()) return {{}, Refused};
        auto E = std::make_shared<Entry>(std::move(Allowed));
        E->owner_ = Who;
        E->revoked_ = Check->stop_;
        E->session_.Notify(Wake{wake_.value_});
        auto Folder = M.value(4).toString();
        if (Folder.isEmpty()) Folder = QDir::homePath();
        if (!absolute(Folder)) return {};
        if (!QFileInfo(Folder).isDir()) return {{}, "file.missing"};
        if (!E->session_.Start(M.value(3).toString(), Folder, {int(M.value(5).toInteger(80)), int(M.value(6).toInteger(28))}))
            return {{}, "shell.refused"};
        auto Id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        std::lock_guard Guard(mutex_);
        // A session that closed during the start has already detached its shells.
        if (Stop.stop_requested()) return {{}, "cancel"};
        if (!room(Gone)) return {{}, "shell.limit"};
        sessions_.insert(Id, E);
        return {{{1, Id}, {2, M.value(3)}}, {}};
    }

    Result run(const Principal& Who, const Request& R, policy::Authority& Auth, std::stop_token Stop)
    {
        const auto& M = R.args_;
        auto Id = M.value(1).toString();
        auto Mode = M.value(2).toString();
        const bool Build = R.op_ == "shell.build";
        if (Build || (Mode == "open" && Id.isEmpty() && R.op_ == "shell")) return open(Who, M, Auth, Stop, Build);
        QList<std::shared_ptr<Entry>> Gone;
        std::lock_guard Guard(mutex_);
        Gone = prune();
        auto E = find(Who, Id);
        if (!E) return {};
        auto& S = E->session_;
        if (R.op_ == "shell.resume") {
            if (M.value(3).toInteger(-1) < 0) return {};
            // The old connection may not have noticed its end yet.
            S.Detach();
            if (!S.Attach(M.value(3).toInteger())) return {};
            E->owner_ = Who;
            E->delivered_ = false;
            SetEvent(wake_.value_);
        } else if (Mode == "close") {
            Gone.append(sessions_.take(Id));
            SetEvent(wake_.value_);
        } else if (Who.session_ != E->owner_.session_) return {};
        else if (Mode == "send") {
            auto Bytes = M.value(3).toByteArray();
            if (Bytes.isEmpty() || Bytes.size() > 16384) return {};
            if (!S.Send(std::move(Bytes))) return {{}, S.ExitCode() ? "shell.ended" : "shell.busy"};
        } else if (Mode == "resize") {
            if (!S.Resize({int(M.value(5).toInteger()), int(M.value(6).toInteger())}) && !S.ExitCode()) return {};
        } else return {};
        return {{{1, Id}}, {}};
    }

    bool wait(const Principal& Who, const Request& R, quint64 Number, std::stop_token Stop, Options::Finish Finish)
    {
        const auto& M = R.args_;
        const auto Id = M.value(1).toString();
        auto Next = std::make_shared<Reader>();
        Next->request_ = Number;
        Next->session_ = Who.session_;
        Next->stop_ = Stop;
        Next->due_ = QDeadlineTimer(std::clamp<qint64>(M.value(7).toInteger(), 0, 20000));
        Next->finish_ = std::move(Finish);
        std::shared_ptr<Reader> Old;
        {
            std::lock_guard Guard(mutex_);
            auto E = find(Who, Id);
            if (!wake_ || !E || E->revoked_.stop_requested() || E->owner_.session_ != Who.session_
                || (M.contains(3) && !E->session_.Ack(M.value(3).toInteger(-1)))) return false;
            Next->cancel_.emplace(Stop, Wake{wake_.value_});
            Old = readers_.value(Id);
            readers_.insert(Id, Next);
            if (!thread_.joinable()) thread_ = std::jthread([this](std::stop_token End) { serve(End); });
        }
        if (Old) Old->finish_(failure(Old->request_, "cancel"));
        SetEvent(wake_.value_);
        return true;
    }

    void serve(std::stop_token Stop)
    {
        while (!Stop.stop_requested()) {
            DWORD Limit = INFINITE;
            QList<std::pair<std::shared_ptr<Reader>, Frame>> Ready;
            {
                std::lock_guard Guard(mutex_);
                for (auto I = readers_.begin(); I != readers_.end();) {
                    const auto R = I.value();
                    const auto E = sessions_.value(I.key());
                    Frame Reply{};
                    if (R->stop_.stop_requested()) Reply = failure(R->request_, "cancel");
                    else if (!E || E->revoked_.stop_requested() || E->owner_.session_ != R->session_) Reply = failure(R->request_, {});
                    else {
                        // Nothing is appended once Finished holds, so the order matters.
                        const bool Done = E->session_.Finished();
                        const auto Chunk = E->session_.Take(16384);
                        if (Chunk.bytes.isEmpty() && !Done && !R->due_.hasExpired()) {
                            Limit = std::min(Limit, DWORD(R->due_.remainingTime()));
                            ++I;
                            continue;
                        }
                        QCborMap Fields{{1, I.key()}, {2, qint64(Chunk.offset)}, {3, Chunk.bytes}};
                        if (Done && Chunk.bytes.isEmpty()) {
                            E->delivered_ = true;
                            Fields.insert(4, true);
                            if (auto Code = E->session_.ExitCode()) Fields.insert(5, qint64(*Code));
                        }
                        Reply = {Kind::Response, R->request_, 0, 0, Encode(Fields)};
                    }
                    Ready.append({R, std::move(Reply)});
                    I = readers_.erase(I);
                }
            }
            for (auto& [R, Reply] : Ready) R->finish_(std::move(Reply));
            WaitForSingleObject(wake_.value_, Limit);
        }
    }

public:
    ~Shells()
    {
        thread_.request_stop();
        SetEvent(wake_.value_);
    }
    void Stop()
    {
        QHash<QString, std::shared_ptr<Entry>> Gone;
        std::lock_guard Guard(mutex_);
        Gone.swap(sessions_);
        SetEvent(wake_.value_);
    }
    void Prune()
    {
        QList<std::shared_ptr<Entry>> Gone;
        std::lock_guard Guard(mutex_);
        Gone = prune();
        SetEvent(wake_.value_);
    }
    void Bind(Options& O, Lookup Find)
    {
        O.features_ << "shell" << "shell.resume" << "shell.build";
        O.closed_ = [this, Previous = O.closed_](const Principal& Who) {
            if (Previous) Previous(Who);
            std::lock_guard Guard(mutex_);
            for (auto& E : sessions_) if (E->owner_.session_ == Who.session_) E->session_.Detach();
        };
        O.defer_ = [this, Find, Previous = O.defer_](const Principal& Who, const Frame& F,
            std::stop_token Stop, Options::Publish Emit, Options::Finish Finish) {
            auto R = Request::Parse(F.Fields());
            if (!R || R->op_ != "shell" || R->args_.value(2) != "read") return Previous && Previous(Who, F, Stop, Emit, Finish);
            auto Auth = Find(Who);
            return Auth && Auth->Allows(Who, policy::Right::Terminal) && wait(Who, *R, F.request_, Stop, Finish);
        };
        O.execute_ = [this, Find, Previous = O.execute_](const Principal& Who, const QString& Channel, const Frame& F,
            std::stop_token Stop, const Options::Publish& Emit) {
            if (Channel != "hc-terminal-v1") return Previous(Who, Channel, F, Stop, Emit);
            auto R = Request::Parse(F.Fields());
            auto Auth = Find(Who);
            QString Code;
            if (Auth && !Auth->Allows(Who, policy::Right::Terminal)) Code = "shell.unavailable";
            else if (R && Auth && !Stop.stop_requested()) {
                auto Result = run(Who, *R, *Auth, Stop);
                if (!Result.fields_.isEmpty()) return Frame{Kind::Response, F.request_, 0, 0, Encode(Result.fields_)};
                Code = Result.code_;
            }
            return failure(F.request_, Code);
        };
    }
};
}
