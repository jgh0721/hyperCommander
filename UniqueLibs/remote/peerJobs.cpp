#include "stdafx.h"
#include "peerJobs.hpp"

/// 고유 라이브러리
#include "panelSessions.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
/// 공통 라이브러리
#include "commonLibs/operations/itemOutcomeStore.hpp"
#include "commonLibs/remote/peer/jobs/jobs.hpp"
#include "commonLibs/remote/storage/read.hpp"
#include "commonLibs/storage/entryIndex.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QCborArray>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QJsonDocument>
#include <QLockFile>
#include <QSaveFile>
#include <QUuid>
#include <condition_variable>
#include <deque>
#include <thread>

namespace hc::remote::panel
{
    using namespace hc::operations;
    using storage::ErrorCategory;
    using storage::Result;

    namespace
    {
        constexpr int maximumSources = 16384;

        QString pcOf(const storage::Locator &At)
        {
            return At.root_.starts_with("hc://") ? Id(At) : QString();
        }

        // 연결을 다시 하면 이어질 수 있는 실패인지. 작업 자체는 그 PC에서 계속된다.
        bool linkFailure(const Frame &F)
        {
            const auto E = remote::Error::Parse(F.Fields());
            return !E || (E->category_ == ErrorCategory::Unavailable && !E->code_.startsWith("job."));
        }

        // 상대가 더 새 버전이면 모르는 값을 보낼 수 있다. 목록 밖의 값은 Otherwise로 본다.
        template <typename E> E known(qint64 Value, E Last, E Otherwise)
        {
            return Value >= 0 && Value <= qint64(Last) ? E(Value) : Otherwise;
        }

        JobState jobState(qint64 Value) { return known(Value, JobState::Cancelled, JobState::Running); }

        QStringList segments(const storage::Locator &At)
        {
            QStringList Parts;
            for (const auto &Part : QString::fromStdString(At.root_).section('/', 3).split('/', Qt::SkipEmptyParts))
                Parts << QString::fromUtf8(QByteArray::fromPercentEncoding(Part.toLatin1()));
            return Parts;
        }

        // 허용한 폴더 가운데 가장 깊은 것을 기준으로 삼는다. 받는 PC도 같은 규칙으로 위치를 찾는다.
        std::optional<peer::Path> locate(const storage::Locator &At, const QList<QPair<int, QStringList>> &Roots)
        {
            const auto Parts = segments(At);
            std::optional<peer::Path> Found;
            qsizetype Depth = -1;
            for (const auto &[Number, Root] : Roots)
            {
                if (Root.size() > Parts.size() || Root.size() <= Depth)
                    continue;
                bool Inside = true;
                for (qsizetype I = 0; Inside && I < Root.size(); ++I)
                    Inside = !Root[I].compare(Parts[I], Qt::CaseInsensitive);
                if (!Inside)
                    continue;
                Depth = Root.size();
                Found = peer::Path{Number, Parts.mid(Depth)};
            }
            if (Found)
                for (const auto &Hop : At.nesting_)
                    Found->hops_ << QString::fromStdString(Hop.entry_).section('/', 0, -1, QString::SectionSkipEmpty);
            return Found;
        }
    } // namespace

    std::optional<PeerWork> PeerWork::Of(const FileOperationRequest &Request)
    {
        PeerWork Work;
        Work.correlationId_ = Request.correlationId_;
        const bool Copying = Request.operation_ == operations::FileOperation::Copy;
        const bool Moving = Request.operation_ == operations::FileOperation::Move;
        const bool Removing = Request.operation_ == operations::FileOperation::Delete;
        Work.pc_ = pcOf(Removing ? (Request.sources_.empty() ? Request.selectionRoot_ : Request.sources_.front().entry_.locator_)
                                 : Request.destination_);
        // 압축 파일에 넣는 일은 맨 위 폴더에만 맡길 수 있다.
        const bool Adding = Copying && Request.destination_.kind_ == storage::LocatorKind::Archive && Request.destination_.nesting_.size() == 1
            && QString::fromStdString(Request.destination_.nesting_.front().entry_).split('/', Qt::SkipEmptyParts).isEmpty();
        if (Work.pc_.isEmpty() || (!Removing && !Adding && Request.destination_.kind_ != storage::LocatorKind::Plugin)
            || RequiresGroupResolution(Request.conflict_))
            return {};
        bool Members = Request.selection_ && Request.selectionRoot_.kind_ == storage::LocatorKind::Archive;
        for (const auto &Source : Request.sources_)
        {
            if (pcOf(Source.entry_.locator_) != Work.pc_)
                return {};
            Members |= Source.entry_.locator_.kind_ == storage::LocatorKind::Archive;
            Work.sources_.push_back(Source.entry_);
        }
        if (Request.selection_ && pcOf(Request.selectionRoot_) != Work.pc_)
            return {};
        // 압축 안의 항목은 밖으로 꺼내거나 지우는 일만 맡길 수 있다.
        if (Members && (Adding || (!Copying && !Removing)))
            return {};
        Work.op_ = Adding ? "addArchive" : Members ? (Removing ? "removeArchive" : "extract") : Copying ? "copy" : Moving ? "move"
            : Removing ? (Request.deleteMode_ == DeleteMode::Recycle ? "recycle" : "delete")
            : Request.operation_ == operations::FileOperation::Rename ? "rename" : "mkdir";
        Work.selection_ = Request.selection_;
        if (!Removing)
            Work.destination_ = Request.destination_;
        if (Adding)
        {
            Work.destination_->nesting_.clear();
            Work.destination_->kind_ = storage::LocatorKind::Plugin;
        }
        Work.createParents_ = Request.createParents_;
        if (Copying || Moving)
        {
            Work.options_.insert(6, Request.conflict_ == ConflictPolicy::Replace ? "replace" : Request.conflict_ == ConflictPolicy::Skip ? "skip"
                : Request.conflict_ == ConflictPolicy::Number ? "number" : "ask");
            if (Adding)
                return Request.includePattern_ == "*" && Request.destinationName_.empty() ? std::optional(std::move(Work)) : std::nullopt;
            Work.options_.insert(8, Members || Request.copyOptions_.metadata_);
            if (!Members && Request.copyOptions_.verify_)
                Work.options_.insert(9, true);
            if (Members && !Request.preservePaths_)
                Work.options_.insert(11, false);
            if (Request.includePattern_ != "*")
                Work.options_.insert(13, QString::fromStdString(Request.includePattern_));
            if (!Request.destinationName_.empty())
            {
                if (Members)
                    return {};
                Work.options_.insert(15, QString::fromStdString(Request.destinationName_));
            }
        }
        if (Request.readOnly_ != ReadOnlyPolicy::Ask)
            Work.readOnly_ = Request.readOnly_ == ReadOnlyPolicy::Allow ? InteractionChoice::ConfirmAll : InteractionChoice::SkipAll;
        return Work;
    }

    // 작업 하나를 끝까지 따라가는 스레드. 연결이 없으면 자고, 돌아오면 같은 작업 번호로 이어 본다.
    class PeerJobs::Tracker final : public IExternalJob
    {
      public:
        Tracker(PeerJobs &Owner, PeerWork Work, QString Operation)
            : scheduler_(Owner.service_->Scheduler()), owner_(&Owner), work_(std::move(Work)), operation_(std::move(Operation)),
              file_(QDir(Owner.directory_).filePath(operation_ + ".json")), lock_(file_ + ".lock")
        {
        }

        const QString &Pc() const { return work_.pc_; }
        bool Finished() const { return finished_; }
        const std::string &Number() const { return id_; }
        // 받는 PC가 작업 번호를 준 뒤에는 이 PC와 상관없이 계속된다.
        bool Submitted() const { return submitted_; }
        bool Chosen(const QString &Name)
        {
            std::lock_guard Lock(mutex_);
            return names_.contains(Name);
        }
        bool Lock()
        {
            // 잠금 파일은 주인 프로세스가 사라지면 다시 얻을 수 있다.
            lock_.setStaleLockTime(0);
            return QDir().mkpath(QFileInfo(file_).path()) && lock_.tryLock(0);
        }

        bool Load()
        {
            QFile File(file_);
            if (File.size() > 1024 * 1024 || !File.open(QIODevice::ReadOnly))
                return false;
            const auto Saved = QJsonDocument::fromJson(File.readAll()).object();
            File.close();
            job_ = Saved["job"].toString();
            work_.pc_ = Saved["pc"].toString();
            work_.metadata_.label_ = Saved["label"].toString().toStdString();
            work_.metadata_.source_ = Saved["source"].toString().toStdString();
            work_.metadata_.destination_ = Saved["destination"].toString().toStdString();
            work_.metadata_.kind_ = known(Saved["kind"].toInt(), JobKind::ComicInfoUndo, JobKind::Unknown);
            work_.deferred_ = work_.foreground_ = false;
            last_.state_ = jobState(Saved["state"].toInt(int(JobState::Running)));
            last_.progress_.bytesDone_ = uint64_t(Saved["done"].toDouble());
            if (Saved.contains("total"))
                last_.progress_.bytesTotal_ = uint64_t(Saved["total"].toDouble());
            last_.completedItems_ = uint64_t(Saved["completed"].toDouble());
            last_.submittedUtcMs_ = qint64(Saved["submitted"].toDouble());
            checked_ = qint64(Saved["checked"].toDouble());
            work_.metadata_.requestedBy_ = ("hc://" + work_.pc_).toStdString();
            submitted_ = !job_.isEmpty();
            return !job_.isEmpty() && ValidId(work_.pc_) && !IsTerminal(last_.state_);
        }

        void Start(const std::string &Id)
        {
            id_ = Id;
            if (!job_.isEmpty())
                scheduler_.Report(id_, [&](JobSnapshot &S) {
                    S.state_ = last_.state_;
                    S.progress_ = last_.progress_;
                    S.completedItems_ = last_.completedItems_;
                    S.submittedUtcMs_ = last_.submittedUtcMs_;
                    S.lostUtcMs_ = checked_;
                });
            thread_ = std::jthread([this](std::stop_token Stop) { run(Stop); });
        }

        JobRequest Request() const
        {
            JobRequest Value;
            Value.metadata_ = work_.metadata_;
            Value.deferred_ = work_.deferred_;
            Value.foreground_ = work_.foreground_;
            Value.correlationId_ = work_.correlationId_.empty() ? operation_.toStdString() : work_.correlationId_;
            return Value;
        }

        // 연결된 뒤에만 client가 있다.
        void Link(std::shared_ptr<Client> Connection)
        {
            {
                std::lock_guard Lock(mutex_);
                client_ = std::move(Connection);
            }
            wake_.notify_all();
        }

        void Stop()
        {
            thread_.request_stop();
            {
                std::lock_guard Lock(mutex_);
                interrupt();
            }
            wake_.notify_all();
            if (thread_.joinable())
                thread_.join();
            if (!finished_)
                save();
            lock_.unlock();
            std::lock_guard Lock(mutex_);
            forget();
        }

        void Control(JobControl Action) override
        {
            {
                std::lock_guard Lock(mutex_);
                if (Action == JobControl::Start)
                    work_.deferred_ = false;
                else
                    commands_.push_back({Action == JobControl::Cancel ? "cancel" : Action == JobControl::Pause ? "pause" : "resume"});
                interrupt();
            }
            wake_.notify_all();
        }

        void Reply(InteractionAnswer Answer) override
        {
            {
                std::lock_guard Lock(mutex_);
                Command Next{question_ == InteractionKind::Password ? "password" : "reply"};
                Next.question_ = QString::fromStdString(Answer.requestId_);
                Next.choice_ = Answer.choice_;
                Next.value_ = QByteArray::fromStdString(Answer.value_);
                SecureZeroMemory(Answer.value_.data(), Answer.value_.size());
                commands_.push_back(std::move(Next));
                interrupt();
            }
            wake_.notify_all();
        }

      private:
        struct Command
        {
            QString action_, question_;
            InteractionChoice choice_ = InteractionChoice::Cancel;
            QByteArray value_;
        };

        // mutex_를 쥔 채 부른다. 상태를 기다리던 요청을 끝내 명령을 바로 보낸다.
        void interrupt()
        {
            if (client_ && waiting_)
                client_->Cancel(waiting_);
        }

        // mutex_를 쥔 채 부른다. 보내지 않은 비밀번호를 지운다.
        void forget()
        {
            for (auto &C : commands_)
                Frame::Wipe(C.value_);
            commands_.clear();
        }

        static qint64 now() { return QDateTime::currentMSecsSinceEpoch(); }

        // 시작해도 되고 연결도 된 상태를 기다린다. 끝내야 하면 비어 있다.
        std::shared_ptr<Client> ready(std::stop_token Stop, bool Submitted)
        {
            std::unique_lock Lock(mutex_);
            wake_.wait(Lock, Stop, [&] {
                const bool Cancelled = !Submitted && std::ranges::any_of(commands_, [](const auto &C) { return C.action_ == "cancel"; });
                return Cancelled || (client_ && !work_.deferred_ && (Submitted || !paused()));
            });
            return Stop.stop_requested() ? nullptr : client_;
        }

        // 아직 보내지 않은 작업의 일시 정지는 이 PC에서 지킨다.
        bool paused() const
        {
            for (auto I = commands_.rbegin(); I != commands_.rend(); ++I)
                if (I->action_ == "pause" || I->action_ == "resume")
                    return I->action_ == "pause";
            return false;
        }

        bool cancelled()
        {
            std::lock_guard Lock(mutex_);
            return std::ranges::any_of(commands_, [](const auto &C) { return C.action_ == "cancel"; });
        }

        void lost(std::shared_ptr<Client> Used, std::stop_token Stop)
        {
            {
                std::lock_guard Lock(mutex_);
                if (client_ == Used)
                    client_.reset();
            }
            scheduler_.Report(id_, [&](JobSnapshot &S) {
                // 아직 보내지 못한 작업은 그 PC에서 실행 중인 것이 아니다. 연결을 기다리는 대기 상태다.
                if (job_.isEmpty())
                {
                    S.state_ = JobState::Queued;
                    return;
                }
                S.lostUtcMs_ = checked_ ? checked_.load() : now();
                S.interaction_.reset();
                if (S.state_ == JobState::WaitingForUser)
                    S.state_ = JobState::Running;
            });
            save();
            QMetaObject::invokeMethod(owner_, [Pc = work_.pc_] { Sessions::Shared().Lost(Pc); }, Qt::QueuedConnection);
            // 연결 상태가 바로 돌아와도 같은 요청을 쉬지 않고 되풀이하지 않는다.
            std::unique_lock Lock(mutex_);
            wake_.wait_for(Lock, Stop, std::chrono::milliseconds(300), [] { return false; });
        }

        void finish(JobState State, std::vector<ItemOutcome> Items = {}, std::optional<storage::Error> Failure = {})
        {
            scheduler_.Complete(id_, State, std::move(Items), std::move(Failure));
            QFile::remove(file_);
            finished_ = true;
            std::lock_guard Lock(mutex_);
            forget();
        }

        static storage::Error failure(const Frame &F)
        {
            const auto E = remote::Error::Parse(F.Fields());
            return E ? storage::Error{E->category_, E->code_.toStdString()} : storage::Error{ErrorCategory::Internal, "protocol.version"};
        }

        void save()
        {
            if (job_.isEmpty())
                return;
            const auto Current = scheduler_.Snapshot(id_);
            if (!Current.HasValue() || IsTerminal(Current.Value().state_))
                return;
            const auto &S = Current.Value();
            QJsonObject Value{{"pc", work_.pc_}, {"job", job_}, {"label", QString::fromStdString(work_.metadata_.label_)},
                {"source", QString::fromStdString(work_.metadata_.source_)}, {"destination", QString::fromStdString(work_.metadata_.destination_)},
                {"kind", int(work_.metadata_.kind_)}, {"state", int(S.state_)}, {"done", double(S.progress_.bytesDone_)},
                {"completed", double(S.completedItems_)}, {"submitted", double(S.submittedUtcMs_)}, {"checked", double(checked_)}};
            if (S.progress_.bytesTotal_)
                Value["total"] = double(*S.progress_.bytesTotal_);
            QSaveFile File(file_);
            const auto Data = QJsonDocument(Value).toJson(QJsonDocument::Compact);
            if (File.open(QIODevice::WriteOnly) && File.write(Data) == Data.size())
                File.commit();
        }

        // 허용한 폴더의 번호와 위치. 빈 폴더에는 번호를 알려 줄 항목이 없으므로 PC의 첫 목록에서 읽는다.
        Result<QList<QPair<int, QStringList>>> roots(const Endpoint &E, const storage::OperationContext &C)
        {
            auto Cursor = MakeReader(E)->Enumerate(*remote::Parse("hc://" + E.id_ + "/"), C).get();
            if (!Cursor.HasValue())
                return Cursor.Failure();
            QList<QPair<int, QStringList>> Found;
            for (bool End = false; !End;)
            {
                auto Page = Cursor.Value()->Next(256, C).get();
                if (!Page.HasValue())
                    return Page.Failure();
                for (const auto &Entry : Page.Value().entries_)
                    Found.append({std::stoi(Entry.hints_.at("peerRoot")),
                        QString::fromStdString(Entry.hints_.at("peerLocation")).split('/', Qt::SkipEmptyParts)});
                End = Page.Value().end_;
            }
            return Found;
        }

        static Result<storage::Unit> parents(const Endpoint &E, const Location &Folder, const storage::OperationContext &C)
        {
            QList<Location> Missing;
            for (std::optional<Location> At = Folder; At; At = remote::Parent(*At))
            {
                const auto Found = E.Stat(*At, C);
                if (Found.HasValue())
                    break;
                if (Found.Failure().category_ != ErrorCategory::NotFound)
                    return Found.Failure();
                Missing.prepend(*At);
            }
            for (const auto &At : Missing)
                if (auto Made = E.Call("fs.write", {{1, Uri(At)}, {3, 4}}, C, true); !Made.HasValue())
                    return Made.Failure();
            return storage::Unit{};
        }

        // 본문을 만든다. 같은 본문과 작업 UUID를 다시 보내면 받는 PC는 새로 실행하지 않고 상태만 돌려준다.
        Result<storage::Unit> build(const Endpoint &E, const storage::OperationContext &C)
        {
            const auto Roots = roots(E, C);
            if (!Roots.HasValue())
                return Roots.Failure();
            const storage::Error Outside{ErrorCategory::AccessDenied, "peer.scope"};
            QCborArray Paths;
            QSet<QString> Names{work_.options_.value(15).toString()};
            const auto Add = [&](const storage::EntrySnapshot &Entry) {
                auto At = locate(Entry.locator_, Roots.Value());
                if (!At || At->segments_.isEmpty())
                    return false;
                Names.insert(QString::fromStdString(Entry.name_));
                // 목록에 보인 그 항목일 때만 바꾸도록 버전을 함께 보낸다.
                if (const auto Seen = Entry.hints_.find("peerExpected"); Seen != Entry.hints_.end())
                    At->expected_ = QByteArray::fromHex(QByteArray::fromStdString(Seen->second));
                Paths.append(At->Fields());
                return true;
            };
            if (work_.selection_)
            {
                if (work_.selection_->Count() > maximumSources)
                    return storage::Error{ErrorCategory::BudgetExceeded, "peer.job-too-many"};
                for (uint64_t Row = 0; Row < work_.selection_->Count();)
                {
                    const auto Page = work_.selection_->Read(Row, 256, C);
                    if (!Page.HasValue())
                        return Page.Failure();
                    if (Page.Value().entries_.empty())
                        break;
                    for (const auto &Entry : Page.Value().entries_)
                        if (!Add(Entry))
                            return Outside;
                    Row += Page.Value().entries_.size();
                }
            }
            for (const auto &Entry : work_.sources_)
                if (!Add(Entry))
                    return Outside;
            if (Paths.size() > maximumSources)
                return storage::Error{ErrorCategory::BudgetExceeded, "peer.job-too-many"};
            {
                std::lock_guard Lock(mutex_);
                names_ = std::move(Names);
            }
            QCborMap Body = work_.options_;
            Body.insert(1, 1);
            Body.insert(2, operation_);
            Body.insert(3, work_.op_);
            if (work_.destination_)
            {
                const auto To = locate(*work_.destination_, Roots.Value());
                if (!To)
                    return Outside;
                if (work_.createParents_)
                {
                    const bool Named = work_.op_ == "mkdir" || work_.op_ == "rename" || (work_.op_ == "createArchive" && !work_.options_.value(12).toBool());
                    const auto Folder = Named ? remote::Parent(*work_.destination_) : work_.destination_;
                    if (Folder)
                        if (auto Made = parents(E, *Folder, C); !Made.HasValue())
                            return Made.Failure();
                }
                Body.insert(5, To->Fields());
            }
            const auto Whole = [&] {
                auto One = Body;
                if (!Paths.isEmpty())
                    One.insert(4, Paths);
                return Encode(One);
            };
            requests_.clear();
            // 통신 규격은 배열 하나에 1,024개까지 받는다.
            constexpr qsizetype Listed = 1024;
            if (Paths.size() <= Listed)
                if (const auto Bytes = Whole(); !Bytes.isEmpty() && Bytes.size() < qsizetype(MaxBody / 2))
                {
                    requests_ << QCborMap{{1, Bytes}};
                    return storage::Unit{};
                }
            QCryptographicHash Hash(QCryptographicHash::Sha256);
            QCborArray Page;
            qsizetype Size = 0;
            const auto Flush = [&] {
                const auto Bytes = Encode({{1, Page}});
                Hash.addData(Bytes);
                requests_ << QCborMap{{1, Bytes}, {2, requests_.size()}};
                Page = {};
                Size = 0;
            };
            for (const auto &Value : std::as_const(Paths))
            {
                Page.append(Value);
                Size += Encode(Value.toMap()).size();
                if (Size > qsizetype(MaxBody / 4) || Page.size() == Listed)
                    Flush();
            }
            if (!Page.isEmpty())
                Flush();
            requests_ << QCborMap{{1, Encode(Body)}, {3, Paths.size()}, {4, Hash.result()}};
            return storage::Unit{};
        }

        // 받는 PC가 작업 번호를 줄 때까지. 실패하거나 취소하면 false.
        bool submit(std::stop_token Stop)
        {
            for (;;)
            {
                const auto Connection = ready(Stop, false);
                if (cancelled())
                    return finish(JobState::Cancelled, {}, storage::Error{ErrorCategory::Cancelled, "cancelled"}), false;
                if (!Connection)
                    return false;
                Endpoint E{Connection, work_.pc_};
                E.peer_ = true;
                storage::OperationContext Context;
                Context.stopToken_ = Stop;
                scheduler_.Report(id_, [](JobSnapshot &S) { S.state_ = JobState::Preparing; S.lostUtcMs_ = 0; });
                if (requests_.isEmpty())
                    if (const auto Built = build(E, Context); !Built.HasValue())
                    {
                        if (Stop.stop_requested())
                            return false;
                        if (Built.Failure().category_ != ErrorCategory::Unavailable)
                            return finish(JobState::Failed, {}, Built.Failure()), false;
                        lost(Connection, Stop);
                        continue;
                    }
                Frame Answer;
                for (const auto &Args : std::as_const(requests_))
                {
                    Answer = Connection->Wait(Connection->Submit({"job.submit", work_.pc_, 0, 30000, Args, operation_}), Stop);
                    if (Answer.kind_ != Kind::Response)
                        break;
                }
                if (Stop.stop_requested())
                    return false;
                if (Answer.kind_ == Kind::Response)
                {
                    job_ = Answer.Fields().value(1).toString();
                    submitted_ = true;
                    requests_.clear();
                    work_.sources_.clear();
                    work_.selection_.reset();
                    checked_ = now();
                    save();
                    return true;
                }
                if (!linkFailure(Answer))
                    return finish(JobState::Failed, {}, failure(Answer)), false;
                lost(Connection, Stop);
            }
        }

        void apply(const QCborMap &M)
        {
            checked_ = now();
            sequence_ = M.value(2).toInteger(sequence_);
            if (!M.contains(3))
            {
                scheduler_.Report(id_, [](JobSnapshot &S) { S.lostUtcMs_ = 0; });
                return;
            }
            std::optional<InteractionRequest> Question;
            if (const auto Q = M.value(10).toMap(); !Q.isEmpty())
            {
                Question.emplace();
                Question->id_ = Q.value(1).toString().toStdString();
                Question->kind_ = known(Q.value(2).toInteger(), InteractionKind::ReadOnlyRemoval, InteractionKind::RetryFailure);
                for (const auto &Choice : Q.value(3).toArray())
                    if (const auto Number = Choice.toInteger(-1); Number >= 0 && Number <= int(InteractionChoice::RenameExisting))
                        Question->choices_.push_back(InteractionChoice(Number));
                Question->source_ = Q.value(4).toString().toStdString();
                Question->destination_ = Q.value(5).toString().toStdString();
                Question->reason_ = Q.value(7).toString().toStdString();
                Question->passwordAttempt_ = unsigned(Q.value(8).toInteger(1));
                std::lock_guard Lock(mutex_);
                question_ = Question->kind_;
                if (work_.readOnly_ && Question->kind_ == InteractionKind::ReadOnlyRemoval
                    && std::ranges::find(Question->choices_, *work_.readOnly_) != Question->choices_.end())
                {
                    commands_.push_back({"reply", Q.value(1).toString(), *work_.readOnly_});
                    Question.reset();
                }
                else if (Question->kind_ == InteractionKind::Password)
                    if (const auto Secret = std::exchange(work_.password_, nullptr); Secret && Question->passwordAttempt_ <= 1)
                    {
                        commands_.push_back({"password", Q.value(1).toString(), InteractionChoice::Confirm, QByteArray::fromStdString(Secret->Value())});
                        Question.reset();
                    }
            }
            const auto State = jobState(M.value(3).toInteger());
            scheduler_.Report(id_, [&](JobSnapshot &S) {
                S.lostUtcMs_ = 0;
                S.interaction_ = Question;
                S.state_ = State == JobState::WaitingForUser && !Question ? JobState::Running : IsTerminal(State) ? S.state_ : State;
                S.progress_.phase_ = known(M.value(4).toInteger(), JobPhase::ReadingArchive, JobPhase::None);
                S.progress_.bytesDone_ = uint64_t(M.value(5).toInteger());
                const auto Total = M.value(6).toInteger(-1);
                S.progress_.bytesTotal_ = Total < 0 ? std::nullopt : std::optional<uint64_t>(Total);
                S.progress_.currentItem_ = M.value(9).toString().toStdString();
                S.bytesPerSecond_ = double(M.value(7).toInteger());
                S.wait_ = {};
                S.wait_.reason_ = known(M.value(8).toInteger(), JobWaitReason::Resource, JobWaitReason::None);
                if (S.wait_.reason_ == JobWaitReason::Resource)
                    S.wait_.resource_ = "path:";
                S.completedItems_ = uint64_t(M.value(11).toInteger());
                S.skippedItems_ = uint64_t(M.value(12).toInteger());
                S.failedItems_ = uint64_t(M.value(13).toInteger());
            });
        }

        static std::vector<ItemOutcome> outcomes(const QCborArray &Rows)
        {
            std::vector<ItemOutcome> Items;
            for (const auto &Value : Rows)
            {
                const auto Row = Value.toArray();
                ItemOutcome Item{Row.at(0).toString().toStdString(), known(Row.at(1).toInteger(), ItemOutcome::Status::Failed, ItemOutcome::Status::Failed)};
                Item.destinationCommitted_ = Row.at(2).toBool();
                Item.sourceRemoved_ = Row.at(3).toBool();
                if (const auto Code = Row.at(4).toString(); !Code.isEmpty())
                    Item.error_ = storage::Error{ErrorCategory::Unavailable, Code.toStdString()};
                Items.push_back(std::move(Item));
            }
            return Items;
        }

        // 끝난 결과를 모두 받은 뒤에만 완료를 알리고, 받았다고 답한다. 도중에 끊기면 다시 연결된 뒤 처음부터 받는다.
        bool complete(const std::shared_ptr<Client> &Connection, const QCborMap &M, std::stop_token Stop)
        {
            const auto Follow = [&](QCborMap Args) {
                return Connection->Wait(Connection->Submit({"job.follow", work_.pc_, 0, 30000, std::move(Args)}), Stop);
            };
            auto Items = outcomes(M.value(15).toArray());
            const auto Total = M.value(11).toInteger() + M.value(12).toInteger() + M.value(13).toInteger();
            // 모두 성공한 결과는 첫 쪽으로 충분하다. 건너뛴 항목과 실패는 빠짐없이 받는다.
            if (M.value(12).toInteger() + M.value(13).toInteger() > 0)
                while (qint64(Items.size()) < Total)
                {
                    const auto Page = Follow({{1, job_}, {2, "get"}, {4, qint64(Items.size())}});
                    if (Stop.stop_requested() || (Page.kind_ != Kind::Response && linkFailure(Page)))
                        return false;
                    auto More = outcomes(Page.Fields().value(15).toArray());
                    if (Page.kind_ != Kind::Response || More.empty())
                        break;
                    std::ranges::move(More, std::back_inserter(Items));
                }
            apply(M);
            std::optional<storage::Error> Failure;
            if (const auto Code = M.value(14).toString(); !Code.isEmpty())
                Failure = storage::Error{M.value(3) == int(JobState::Cancelled) ? ErrorCategory::Cancelled : ErrorCategory::Unavailable, Code.toStdString()};
            finish(jobState(M.value(3).toInteger()), std::move(Items), std::move(Failure));
            Follow({{1, job_}, {2, "ack"}, {3, M.value(2).toInteger()}});
            return true;
        }

        void run(std::stop_token Stop)
        {
            if (job_.isEmpty() && !submit(Stop))
                return;
            sequence_ = -1;
            while (const auto Connection = ready(Stop, true))
            {
                QCborMap Args{{1, job_}, {2, "wait"}, {3, sequence_}};
                std::optional<Command> Sent;
                Ticket Request;
                {
                    std::lock_guard Lock(mutex_);
                    if (!commands_.empty())
                    {
                        Sent = std::move(commands_.front());
                        commands_.pop_front();
                        Args = {{1, job_}, {2, Sent->action_}};
                        if (!Sent->question_.isEmpty())
                            Args.insert(3, Sent->question_);
                        if (Sent->action_ == "password")
                            Args.insert(4, Sent->value_);
                        else if (Sent->action_ == "reply")
                        {
                            Args.insert(4, int(Sent->choice_));
                            if (Sent->choice_ == InteractionChoice::Rename)
                                Args.insert(5, QString::fromUtf8(Sent->value_));
                        }
                    }
                    else if (sequence_ < 0)
                        Args = {{1, job_}, {2, "get"}};
                    Request = Connection->Submit({"job.follow", work_.pc_, 0, 30000, Args});
                    waiting_ = Sent ? 0 : Request.id_;
                }
                const auto Answer = Connection->Wait(Request, Stop);
                bool Interrupted = false;
                {
                    std::lock_guard Lock(mutex_);
                    waiting_ = 0;
                    Interrupted = !commands_.empty();
                    if (Sent && Answer.kind_ != Kind::Response && linkFailure(Answer))
                        commands_.push_front(std::move(*Sent)); // 보냈는지 알 수 없는 명령은 다시 연결된 뒤 한 번 더 보낸다. 같은 명령은 결과가 같다.
                    else if (Sent)
                        Frame::Wipe(Sent->value_);
                }
                if (Stop.stop_requested())
                    return;
                if (Answer.kind_ == Kind::Response)
                {
                    const auto Fields = Answer.Fields();
                    if (!IsTerminal(jobState(Fields.value(3).toInteger(int(JobState::Running)))))
                        apply(Fields);
                    else if (complete(Connection, Fields, Stop))
                        return;
                    else if (!Stop.stop_requested())
                    {
                        sequence_ = -1;
                        lost(Connection, Stop);
                    }
                    continue;
                }
                if (const auto E = remote::Error::Parse(Answer.Fields()); E && E->category_ == ErrorCategory::Cancelled && (Interrupted || !Sent))
                    continue;
                if (linkFailure(Answer))
                {
                    sequence_ = -1;
                    lost(Connection, Stop);
                    continue;
                }
                // 이미 끝난 작업에 보낸 명령이나 지난 질문의 답은 거절된다. 지금 상태를 다시 읽는다.
                if (Sent)
                {
                    sequence_ = -1;
                    continue;
                }
                auto Reason = failure(Answer);
                if (Reason.code_ == "peer.scope")
                    Reason = {ErrorCategory::NotFound, "peer.job-missing"};
                return finish(JobState::Failed, {}, std::move(Reason));
            }
        }

        JobScheduler &scheduler_;
        PeerJobs *owner_;
        PeerWork work_;
        QString operation_, file_, job_;
        QLockFile lock_;
        std::string id_;
        JobSnapshot last_;
        QList<QCborMap> requests_;
        qint64 sequence_ = -1;
        std::atomic<qint64> checked_ = 0;
        std::atomic_bool finished_ = false, submitted_ = false;
        std::mutex mutex_;
        std::condition_variable_any wake_;
        std::shared_ptr<Client> client_;
        std::deque<Command> commands_;
        QSet<QString> names_;
        InteractionKind question_ = InteractionKind::Provider;
        quint64 waiting_ = 0;
        std::jthread thread_;
    };

    std::shared_ptr<PeerJobs> PeerJobs::Acquire(std::shared_ptr<FileJobService> Service)
    {
        static QHash<FileJobService *, std::weak_ptr<PeerJobs>> Active;
        Active.removeIf([](const auto &One) { return One.value().expired(); });
        if (auto Existing = Active.value(Service.get()).lock())
            return Existing;
        const auto Key = Service.get();
        const auto Config = settings::Paths().directory_;
        auto Created = std::make_shared<PeerJobs>(std::move(Service), Config.isEmpty() ? QString() : QDir(Config).filePath("peer-jobs"));
        Active.insert(Key, Created);
        return Created;
    }

    PeerJobs::PeerJobs(std::shared_ptr<FileJobService> Service, QString Directory)
        : service_(std::move(Service)), directory_(std::move(Directory))
    {
        Sessions::Shared().Observe(this, [this](const QString &Pc) { linkChanged(Pc); });
        connect(qApp, &QCoreApplication::aboutToQuit, this, [this] { Stop(); });
        restore();
    }

    PeerJobs::~PeerJobs() { Stop(); }

    void PeerJobs::Stop()
    {
        for (const auto &One : std::exchange(trackers_, {}))
            One->Stop();
    }

    void PeerJobs::linkChanged(const QString &Pc)
    {
        auto &Links = Sessions::Shared();
        const auto Connection = Links.Status(Pc) == State::Ready ? Links.Connection() : nullptr;
        std::erase_if(trackers_, [](const auto &One) {
            if (One->Finished())
                One->Stop();
            return One->Finished();
        });
        for (const auto &One : trackers_)
            if (One->Pc() == Pc)
                One->Link(Connection);
    }

    Result<JobHandle> PeerJobs::Submit(PeerWork Work)
    {
        const auto Pc = Work.pc_;
        auto One = std::make_shared<Tracker>(*this, std::move(Work), QUuid::createUuid().toString(QUuid::WithoutBraces));
        if (!One->Lock())
            return storage::Error{ErrorCategory::Unavailable, "job-journal-exception"};
        auto Handle = service_->Scheduler().Attach(One->Request(), One);
        if (!Handle.HasValue())
            return Handle.Failure();
        trackers_.push_back(One);
        One->Start(Handle.Value().id_);
        linkChanged(Pc);
        return Handle;
    }

    bool PeerJobs::Chosen(const std::string &Id, const QString &Name) const
    {
        return std::ranges::any_of(trackers_, [&](const auto &One) { return One->Number() == Id && One->Chosen(Name); });
    }

    bool PeerJobs::Continues(const std::string &Id) const
    {
        return std::ranges::any_of(trackers_, [&](const auto &One) { return One->Number() == Id && One->Submitted() && !One->Finished(); });
    }

    void PeerJobs::restore()
    {
        if (directory_.isEmpty())
            return;
        QSet<QString> Pcs;
        for (const auto &Name : QDir(directory_).entryList({"*.json"}, QDir::Files | QDir::NoSymLinks, QDir::Time | QDir::Reversed))
        {
            const auto Operation = Name.chopped(5);
            if (!ValidId(Operation))
                continue;
            auto One = std::make_shared<Tracker>(*this, PeerWork{}, Operation);
            // 다른 HC 프로세스가 따라가는 작업은 그쪽에만 보인다.
            if (!One->Lock() || !One->Load())
                continue;
            auto Handle = service_->Scheduler().Attach(One->Request(), One);
            if (!Handle.HasValue())
                return;
            trackers_.push_back(One);
            One->Start(Handle.Value().id_);
            Pcs.insert(One->Pc());
        }
        for (const auto &Pc : Pcs)
            linkChanged(Pc);
    }
} // namespace hc::remote::panel
