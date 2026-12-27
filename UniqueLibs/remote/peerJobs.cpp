#include "stdafx.h"
#include "peerJobs.hpp"

/// 고유 라이브러리
#include "panelSessions.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
/// 공통 라이브러리
#include "commonLibs/operations/itemOutcomeStore.hpp"
#include "commonLibs/remote/peer/jobs/jobs.hpp"
#include "commonLibs/remote/storage/write.hpp"
#include "commonLibs/storage/entryIndex.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QCborArray>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QJsonDocument>
#include <QLockFile>
#include <QSaveFile>
#include <QScopeGuard>
#include <QUuid>
#include <condition_variable>
#include <deque>
#include <map>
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
                    if (const auto Entry = QString::fromStdString(Hop.entry_).section('/', 0, -1, QString::SectionSkipEmpty); !Entry.isEmpty())
                        Found->hops_ << Entry;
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
        const bool ToArchive = !Removing && Request.destination_.kind_ == storage::LocatorKind::Archive;
        Work.pc_ = pcOf(Removing ? (Request.sources_.empty() ? Request.selectionRoot_ : Request.sources_.front().entry_.locator_)
                                 : Request.destination_);
        // 압축 안의 압축 파일에는 넣을 수 없다.
        const bool Adding = ToArchive && (Copying || Moving) && Request.destination_.nesting_.size() == 1;
        if (Work.pc_.isEmpty() || (!Removing && !Adding && Request.destination_.kind_ != storage::LocatorKind::Plugin)
            || RequiresGroupResolution(Request.conflict_))
            return {};
        bool Members = Request.selection_ && Request.selectionRoot_.kind_ == storage::LocatorKind::Archive;
        // 같은 압축 파일 안에서 자리만 옮기는 일은 그 PC가 한 번에 한다.
        bool Inside = Adding && (!Request.selection_ || SameArchiveContainer(Request.selectionRoot_, Request.destination_));
        for (const auto &Source : Request.sources_)
        {
            if (pcOf(Source.entry_.locator_) != Work.pc_)
                return {};
            Members |= Source.entry_.locator_.kind_ == storage::LocatorKind::Archive;
            Inside &= SameArchiveContainer(Source.entry_.locator_, Request.destination_);
            if (Adding && (Source.entry_.locator_.nesting_.size() > 1 || Source.entry_.hints_.contains("virtualArchiveRoot")))
                return {};
            Work.sources_.push_back(Source.entry_);
        }
        if (Request.selection_ && pcOf(Request.selectionRoot_) != Work.pc_)
            return {};
        // 압축 안의 항목은 꺼내거나 지우거나 다른 압축 파일에 넣는 일만 맡길 수 있다.
        if (Members && (Adding ? Moving && !Inside : !Copying && !Removing))
            return {};
        if (Adding && Request.selection_ && Request.selectionRoot_.nesting_.size() > 1)
            return {};
        Work.op_ = Adding ? "addArchive" : Members ? (Removing ? "removeArchive" : "extract") : Copying ? "copy" : Moving ? "move"
            : Removing ? (Request.deleteMode_ == DeleteMode::Recycle ? "recycle" : "delete")
            : Request.operation_ == operations::FileOperation::Rename ? "rename" : "mkdir";
        Work.selection_ = Request.selection_;
        if (!Removing)
            Work.destination_ = Request.destination_;
        if (Adding && Moving)
            Work.options_.insert(18, true);
        Work.createParents_ = Request.createParents_ && !Adding;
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

    std::optional<PeerWork> PeerWork::Into(const FileOperationRequest &Request)
    {
        PeerWork Work;
        Work.pc_ = pcOf(Request.destination_);
        if (Work.pc_.isEmpty() || Request.destination_.kind_ != storage::LocatorKind::Archive || Request.destination_.nesting_.size() != 1
            || (Request.operation_ != operations::FileOperation::Copy && Request.operation_ != operations::FileOperation::Move)
            || RequiresGroupResolution(Request.conflict_))
            return {};
        Work.op_ = "addArchive";
        Work.correlationId_ = Request.correlationId_;
        Work.destination_ = Request.destination_;
        Work.selection_ = Request.selection_;
        for (const auto &Source : Request.sources_)
            Work.sources_.push_back(Source.entry_);
        Work.options_.insert(6, Request.conflict_ == ConflictPolicy::Replace ? "replace" : Request.conflict_ == ConflictPolicy::Skip ? "skip" : "ask");
        return Work;
    }

    namespace
    {
        // 압축 파일 옆 임시 폴더에 보낸 항목 하나와 그 안의 위치.
        struct Sent
        {
            ItemOutcome outcome_;
            QString place_;
        };

        // 임시 폴더 아래의 위치면 그 폴더를 기준으로 한 상대 경로.
        std::optional<QString> placeIn(const std::string &Text, const storage::Locator &Folder)
        {
            const auto At = storage::ParseLocator(Text);
            if (!At.HasValue() || At.Value().kind_ != Folder.kind_ || !At.Value().root_.starts_with(Folder.root_ + '/'))
                return {};
            return segments(At.Value()).mid(segments(Folder).size()).join('/');
        }

        // 보낸 항목마다 어디에 놓였는지 적는다. 이름이 겹쳐 새 이름을 받은 항목도 그 PC의 결과와 맞출 수 있다.
        class SendTask final : public IJobTask
        {
          public:
            SendTask(std::unique_ptr<IJobTask> Task, storage::Locator Folder, std::shared_ptr<std::vector<Sent>> Items)
                : task_(std::move(Task)), folder_(std::move(Folder)), items_(std::move(Items))
            {
            }
            JobStep Advance(JobStepContext Context) override
            {
                auto Step = task_->Advance(std::move(Context));
                if (Step.item_)
                {
                    Sent Item{*Step.item_, Step.progress_ ? placeIn(Step.progress_->destination_, folder_).value_or(QString()) : QString()};
                    if (Step.replaceItem_ && *Step.replaceItem_ < items_->size())
                        (*items_)[*Step.replaceItem_] = std::move(Item);
                    else
                        items_->push_back(std::move(Item));
                }
                for (const auto &Item : Step.items_)
                    items_->push_back({Item, {}});
                return Step;
            }
            CompletedEffects TakeCompletedEffects() override { return task_->TakeCompletedEffects(); }
            std::vector<storage::Error> Finalize(JobState State) override
            {
                task_->finalizeProgress_ = finalizeProgress_;
                return task_->Finalize(State);
            }

          private:
            std::unique_ptr<IJobTask> task_;
            storage::Locator folder_;
            std::shared_ptr<std::vector<Sent>> items_;
        };
    } // namespace

    // 작업 하나를 끝까지 따라가는 스레드. 연결이 없으면 자고, 돌아오면 같은 작업 번호로 이어 본다.
    class PeerJobs::Tracker final : public IExternalJob
    {
      public:
        Tracker(PeerJobs &Owner, PeerWork Work, QString Operation)
            : scheduler_(Owner.service_->Scheduler()), owner_(&Owner), work_(std::move(Work)), operation_(std::move(Operation)),
              file_(QDir(Owner.directory_).filePath(operation_ + ".json")), lock_(file_ + ".lock"), needed_(bool(work_.send_))
        {
        }

        const QString &Pc() const { return work_.pc_; }
        bool Finished() const { return finished_; }
        const std::string &Number() const { return id_; }
        // 받는 PC가 작업 번호를 준 뒤에는 이 PC와 상관없이 계속된다.
        bool Submitted() const { return submitted_; }
        bool Here() const { return here_; }
        bool Needed() const { return needed_; }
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
            // 원본을 지울 방법은 HC와 함께 사라졌다. 그 PC의 결과만 받는다.
            orphan_ = Saved["removes"].toBool();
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
            if (work_.remove_ || orphan_)
                Value["removes"] = true;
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
                if (work_.send_)
                {
                    Names.insert(QString::fromStdString(Entry.name_));
                    return true;
                }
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
                if (!work_.send_ && work_.selection_->Count() > maximumSources)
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
            if (work_.send_)
                Body.insert(17, operation_);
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

        // 연결이 끊겼다 이어지면 그 PC는 알려 준 비밀번호를 잊는다. 이 작업의 압축 파일을 다시 열어 본다. 잠겨 있으면 이때 묻는다.
        storage::Result<storage::Unit> unlock(Endpoint Server, storage::OperationContext Context)
        {
            std::map<std::string, storage::Locator> Archives;
            const auto Add = [&](const storage::Locator &At) {
                if (At.kind_ == storage::LocatorKind::Archive)
                    Archives.try_emplace(At.root_, At);
            };
            if (work_.destination_)
                Add(*work_.destination_);
            for (const auto &Source : work_.sources_)
                Add(Source.locator_);
            if (work_.selection_ && work_.selection_->Count())
                if (const auto Page = work_.selection_->Read(0, 1, Context); Page.HasValue() && !Page.Value().entries_.empty())
                    Add(Page.Value().entries_.front().locator_);
            Server.password_ = plugins::PromptArchivePassword;
            const auto Reader = MakeReader(Server);
            for (auto &[Root, At] : Archives)
            {
                At.nesting_.resize(1);
                At.nesting_.front().entry_ = "/";
                auto Listing = Reader->Enumerate(At, Context).get();
                if (!Listing.HasValue())
                    return Listing.Failure();
                if (const auto Page = Listing.Value()->Next(1, Context).get(); !Page.HasValue())
                    return Page.Failure();
            }
            return storage::Unit{};
        }

        // 받는 PC가 작업 번호를 줄 때까지. 실패하거나 취소하면 false.
        bool submit(std::stop_token Stop)
        {
            for (bool Unlocked = false;;)
            {
                const auto Connection = ready(Stop, false);
                if (cancelled())
                {
                    if (work_.send_ && Connection)
                        discard(Connection);
                    return settle(JobState::Cancelled, {}, storage::Error{ErrorCategory::Cancelled, "cancelled"}), false;
                }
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
                        {
                            if (work_.send_)
                                discard(Connection);
                            return settle(JobState::Failed, {}, Built.Failure()), false;
                        }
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
                    work_.send_ = {};
                    needed_ = work_.remove_.has_value();
                    checked_ = now();
                    save();
                    return true;
                }
                if (!linkFailure(Answer))
                {
                    auto Reason = failure(Answer);
                    if (Reason.code_ == "archive-password-required" && !std::exchange(Unlocked, true))
                    {
                        const auto Opened = unlock(E, Context);
                        if (Stop.stop_requested())
                            return false;
                        if (Opened.HasValue())
                            continue;
                        Reason = Opened.Failure();
                    }
                    if (work_.send_)
                        discard(Connection);
                    return settle(Reason.category_ == ErrorCategory::Cancelled ? JobState::Cancelled : JobState::Failed, {}, Reason), false;
                }
                lost(Connection, Stop);
            }
        }

        // 임시 폴더를 지워 달라고 한다. 답을 받지 못해도 그 PC가 스스로 지운다.
        void discard(const std::shared_ptr<Client> &Connection)
        {
            Connection->Wait(Connection->Submit({"job.stage", work_.pc_, 0, 5000, {{1, archive_}, {2, "close"}, {3, operation_}}}), {});
        }

        // 여러 단계를 막대 하나로 보인다. 단계마다 같은 너비를 갖고 뒤로 가지 않는다.
        void share(JobProgress &P, int Stage)
        {
            const bool Work = P.workTotal_.value_or(0) > 0;
            const auto Total = Work ? *P.workTotal_ : P.bytesTotal_.value_or(0);
            const auto Done = double(Work ? P.workDone_.value_or(0) : P.bytesDone_);
            bar_ = std::max(bar_, Stage + (Total ? std::clamp(Done / double(Total), 0.0, 1.0) : 0.0));
            // 남은 시간은 막대의 남은 양을 속도로 나눈 값이다. 그래서 단위를 지금 단계의 바이트로 둔다.
            const uint64_t Unit = Total ? Total : 1000000;
            P.workDone_ = uint64_t(double(Unit) * bar_);
            P.workTotal_ = Unit * (work_.remove_ ? 3 : 2);
        }

        // 임시 폴더 대신 사용자가 고른 압축 파일 안의 위치로 보인다.
        std::string shown(const std::string &Text) const
        {
            const auto Place = placeIn(Text, folder_);
            if (!Place)
                return Text;
            auto At = *work_.destination_;
            auto &Entry = At.nesting_.back().entry_;
            if (!Entry.ends_with('/'))
                Entry += '/';
            Entry += Place->toStdString();
            return Serialize(At);
        }

        // 이 PC가 직접 하는 단계를 실행하고 그 상태를 이 작업의 상태로 보인다. HC가 끝나는 중이면 비어 있다.
        std::optional<JobResult> local(PreparedJob Job, int Stage, std::stop_token Stop)
        {
            JobScheduler Worker(std::make_shared<commands::EventHub>());
            Job.request_.deferred_ = false;
            Job.request_.foreground_ = true;
            Job.request_.operation_.providerInteractions_ = true;
            const auto Handle = Worker.Submit(std::move(Job.request_), std::move(Job.task_));
            if (!Handle.HasValue())
            {
                JobResult Result;
                Result.snapshot_.state_ = JobState::Failed;
                Result.snapshot_.error_ = Handle.Failure();
                return Result;
            }
            const auto &[Id, Completion] = Handle.Value();
            here_ = true;
            const auto Leave = qScopeGuard([&] {
                here_ = false;
                scheduler_.Report(id_, [](JobSnapshot &S) {
                    S.interaction_.reset();
                    S.error_.reset();
                    S.wait_ = {};
                    S.retryAttempt_ = 0;
                    S.bytesPerSecond_ = 0;
                    S.state_ = JobState::Preparing;
                });
            });
            std::string Asked;
            for (;;)
            {
                std::deque<Command> Next;
                {
                    std::unique_lock Lock(mutex_);
                    wake_.wait_for(Lock, Stop, std::chrono::milliseconds(100), [&] { return !commands_.empty(); });
                    Next = std::exchange(commands_, {});
                }
                if (Stop.stop_requested())
                {
                    Worker.Cancel(Id);
                    Completion.wait();
                    return {};
                }
                for (auto &C : Next)
                {
                    if (C.action_ == "cancel")
                        Worker.Cancel(Id);
                    else if (C.action_ == "pause" || C.action_ == "resume")
                        Worker.Pause(Id, C.action_ == "pause");
                    else if (!Worker.Reply(Id, {C.question_.toStdString(), C.choice_, C.value_.toStdString()}).HasValue())
                        Asked.clear(); // 받아들이지 않은 답이다. 같은 질문을 다시 보인다.
                    Frame::Wipe(C.value_);
                }
                if (Completion.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
                    return Completion.get();
                const auto Current = Worker.Snapshot(Id);
                if (!Current.HasValue())
                    continue;
                const auto &Now = Current.Value();
                scheduler_.Report(id_, [&](JobSnapshot &S) {
                    S.lostUtcMs_ = 0;
                    S.state_ = Now.state_ == JobState::Queued || IsTerminal(Now.state_) ? JobState::Preparing : Now.state_;
                    S.progress_ = Now.progress_;
                    S.progress_.destination_ = shown(S.progress_.destination_);
                    share(S.progress_, Stage);
                    S.wait_ = Now.wait_;
                    S.error_ = Now.error_;
                    S.retryAttempt_ = Now.retryAttempt_;
                    S.bytesPerSecond_ = Now.bytesPerSecond_;
                    S.completedItems_ = Now.completedItems_;
                    S.skippedItems_ = Now.skippedItems_;
                    S.failedItems_ = Now.failedItems_;
                    if (!Now.interaction_)
                        S.interaction_.reset();
                    else if (Asked != Now.interaction_->id_)
                    {
                        S.interaction_ = Now.interaction_;
                        S.interaction_->destination_ = shown(S.interaction_->destination_);
                    }
                    else if (!S.interaction_)
                        S.state_ = JobState::Running; // 답은 했지만 아직 전달하지 않았다.
                });
                Asked = Now.interaction_ ? Now.interaction_->id_ : std::string{};
                if (Now.interaction_)
                {
                    std::lock_guard Lock(mutex_);
                    question_ = Now.interaction_->kind_;
                }
            }
        }

        // 결과와 어긋나지 않게 개수를 다시 센 뒤 끝낸다.
        void settle(JobState State, std::vector<ItemOutcome> Items, std::optional<storage::Error> Failure)
        {
            const auto Count = [&](ItemOutcome::Status Status) {
                return uint64_t(std::ranges::count_if(Items, [&](const auto &Item) { return Item.status_ == Status; }));
            };
            scheduler_.Report(id_, [&](JobSnapshot &S) {
                S.completedItems_ = Count(ItemOutcome::Status::Completed);
                S.skippedItems_ = Count(ItemOutcome::Status::Skipped);
                S.failedItems_ = Count(ItemOutcome::Status::Failed);
                if (State == JobState::Completed && S.progress_.workTotal_)
                    S.progress_.workDone_ = S.progress_.workTotal_;
            });
            finish(State, std::move(Items), std::move(Failure));
        }

        // 그 PC 밖의 원본을 압축 파일 옆 임시 폴더로 보낸다. 더 할 일이 없으면 false.
        bool send(std::stop_token Stop)
        {
            std::shared_ptr<Client> Connection;
            for (;;)
            {
                Connection = ready(Stop, false);
                if (cancelled())
                    return finish(JobState::Cancelled, {}, storage::Error{ErrorCategory::Cancelled, "cancelled"}), false;
                if (!Connection)
                    return false;
                Endpoint E{Connection, work_.pc_};
                E.peer_ = true;
                storage::OperationContext Context;
                Context.stopToken_ = Stop;
                scheduler_.Report(id_, [](JobSnapshot &S) { S.state_ = JobState::Preparing; S.lostUtcMs_ = 0; });
                auto Outer = *work_.destination_;
                Outer.kind_ = storage::LocatorKind::Plugin;
                Outer.nesting_.clear();
                const auto Roots = roots(E, Context);
                if (Stop.stop_requested())
                    return false;
                if (!Roots.HasValue() && Roots.Failure().category_ != ErrorCategory::Unavailable)
                    return finish(JobState::Failed, {}, Roots.Failure()), false;
                if (Roots.HasValue())
                {
                    const auto At = locate(Outer, Roots.Value());
                    const auto Up = remote::Parent(Outer);
                    if (!At || !Up)
                        return finish(JobState::Failed, {}, storage::Error{ErrorCategory::AccessDenied, "peer.scope"}), false;
                    archive_ = At->Fields();
                    const auto Answer = Connection->Wait(
                        Connection->Submit({"job.stage", work_.pc_, 0, 30000, {{1, archive_}, {2, "open"}, {3, operation_}}}), Stop);
                    if (Stop.stop_requested())
                        return false;
                    if (Answer.kind_ == Kind::Response)
                    {
                        const auto Folder = remote::Child(*Up, Answer.Fields().value(1).toString().toUtf8());
                        if (!Folder)
                            return finish(JobState::Failed, {}, storage::Error{ErrorCategory::Internal, "protocol.version"}), false;
                        folder_ = *Folder;
                        break;
                    }
                    if (!linkFailure(Answer))
                        return finish(JobState::Failed, {}, failure(Answer)), false;
                }
                lost(Connection, Stop);
            }
            Endpoint E{Connection, work_.pc_};
            E.peer_ = true;
            auto Job = work_.send_(folder_, MakeWriter(E));
            std::optional<JobResult> Result;
            if (Job.HasValue())
            {
                Job.Value().task_ = std::make_unique<SendTask>(std::move(Job.Value().task_), folder_, sent_);
                Result = local(std::move(Job.Value()), 0, Stop);
                if (!Result)
                {
                    Connection->Submit({"job.stage", work_.pc_, 0, 5000, {{1, archive_}, {2, "close"}, {3, operation_}}});
                    return false;
                }
            }
            const auto State = Result ? Result->snapshot_.state_ : JobState::Failed;
            const bool Any = std::ranges::any_of(*sent_, [](const auto &One) { return One.outcome_.destinationCommitted_; });
            if (State == JobState::Completed && Any)
                return true;
            discard(Connection);
            // 압축 파일은 그대로다. 보내기만 한 항목을 완료로 세지 않는다.
            std::vector<ItemOutcome> Items;
            for (const auto &One : *sent_)
                if (One.outcome_.status_ != ItemOutcome::Status::Completed)
                    Items.push_back(One.outcome_);
            // 연결을 기다리던 항목은 취소 때문에 멈춘 것이다. 실패로 알리지 않는다.
            if (State == JobState::Cancelled)
                for (auto &Item : Items)
                    if (Item.error_ && Item.error_->category_ == ErrorCategory::Unavailable)
                        Item.error_ = storage::Error{ErrorCategory::Cancelled, "cancelled"};
            settle(State, std::move(Items), Result ? Result->snapshot_.error_ : std::optional(Job.Failure()));
            return false;
        }

        // 그 PC의 결과를 보낸 항목에 맞춘다. 확인하지 못한 항목은 넣지 않은 것으로 보고 원본을 남긴다.
        std::vector<ItemOutcome> match(const QCborArray &Rows, bool Every) const
        {
            QHash<QString, QCborArray> Known;
            for (const auto &Value : Rows)
                if (const auto Row = Value.toArray(); !Row.at(5).toString().isEmpty())
                    Known.insert(Row.at(5).toString().toLower(), Row);
            std::vector<ItemOutcome> Items;
            for (const auto &One : *sent_)
            {
                auto Item = One.outcome_;
                if (Item.status_ == ItemOutcome::Status::Completed && !Every)
                {
                    const auto Row = One.place_.isEmpty() ? QCborArray() : Known.value(One.place_.toLower());
                    if (Row.isEmpty())
                    {
                        Item.status_ = ItemOutcome::Status::Skipped;
                        Item.destinationCommitted_ = false;
                    }
                    else
                    {
                        const auto Found = outcome(Row);
                        Item.status_ = Found.status_;
                        Item.error_ = Found.error_;
                        Item.destinationCommitted_ = Found.destinationCommitted_;
                    }
                }
                Items.push_back(std::move(Item));
            }
            return Items;
        }

        // 압축 파일에 들어간 항목의 원본을 지운다. HC가 끝나는 중이면 false.
        bool remove(std::vector<ItemOutcome> Items, std::stop_token Stop)
        {
            auto Request = std::move(*work_.remove_);
            Request.copied_ = std::make_shared<const std::vector<ItemOutcome>>(Items);
            auto Job = PrepareMoveOperation(std::move(Request));
            if (!Job.HasValue())
                return settle(JobState::Failed, std::move(Items), Job.Failure()), true;
            auto Result = local(std::move(Job.Value()), 2, Stop);
            if (!Result)
                return false;
            auto Failure = Result->snapshot_.error_;
            if (!Failure && !Result->cleanupErrors_.empty())
                Failure = Result->cleanupErrors_.front();
            settle(Result->snapshot_.state_, std::move(Result->items_), std::move(Failure));
            return true;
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
                if (!sent_->empty())
                    share(S.progress_, 1);
                S.completedItems_ = uint64_t(M.value(11).toInteger());
                S.skippedItems_ = uint64_t(M.value(12).toInteger());
                S.failedItems_ = uint64_t(M.value(13).toInteger());
            });
        }

        static ItemOutcome outcome(const QCborArray &Row)
        {
            ItemOutcome Item{Row.at(0).toString().toStdString(), known(Row.at(1).toInteger(), ItemOutcome::Status::Failed, ItemOutcome::Status::Failed)};
            Item.destinationCommitted_ = Row.at(2).toBool();
            Item.sourceRemoved_ = Row.at(3).toBool();
            if (const auto Code = Row.at(4).toString(); !Code.isEmpty())
                Item.error_ = storage::Error{ErrorCategory::Unavailable, Code.toStdString()};
            return Item;
        }

        static std::vector<ItemOutcome> outcomes(const QCborArray &Rows)
        {
            std::vector<ItemOutcome> Items;
            for (const auto &Row : Rows)
                Items.push_back(outcome(Row.toArray()));
            return Items;
        }

        // 끝난 결과를 모두 받은 뒤에만 완료를 알리고, 받았다고 답한다. 도중에 끊기면 다시 연결된 뒤 처음부터 받는다.
        bool complete(const std::shared_ptr<Client> &Connection, const QCborMap &M, std::stop_token Stop)
        {
            const auto Follow = [&](QCborMap Args) {
                return Connection->Wait(Connection->Submit({"job.follow", work_.pc_, 0, 30000, std::move(Args)}), Stop);
            };
            auto Rows = M.value(15).toArray();
            const auto Total = M.value(11).toInteger() + M.value(12).toInteger() + M.value(13).toInteger();
            // 모두 성공한 결과는 첫 쪽으로 충분하다. 건너뛴 항목과 실패는 빠짐없이 받는다.
            const bool Every = M.value(12).toInteger() + M.value(13).toInteger() == 0;
            while (!Every && Rows.size() < Total)
            {
                const auto Page = Follow({{1, job_}, {2, "get"}, {4, Rows.size()}});
                if (Stop.stop_requested() || (Page.kind_ != Kind::Response && linkFailure(Page)))
                    return false;
                const auto More = Page.Fields().value(15).toArray();
                if (Page.kind_ != Kind::Response || More.isEmpty())
                    break;
                for (const auto &Row : More)
                    Rows.append(Row);
            }
            apply(M);
            std::optional<storage::Error> Failure;
            if (const auto Code = M.value(14).toString(); !Code.isEmpty())
                Failure = storage::Error{M.value(3) == int(JobState::Cancelled) ? ErrorCategory::Cancelled : ErrorCategory::Unavailable, Code.toStdString()};
            const auto State = jobState(M.value(3).toInteger());
            const bool Added = State == JobState::Completed;
            if (sent_->empty())
            {
                if (orphan_ && Added)
                    finish(JobState::Failed, outcomes(Rows), storage::Error{ErrorCategory::Unavailable, "peer.move-source-kept"});
                else
                    finish(State, outcomes(Rows), std::move(Failure));
            }
            else if (!Added)
                settle(State, Rows.isEmpty() ? std::vector<ItemOutcome>{} : match(Rows, false), std::move(Failure));
            else if (auto Items = match(Rows, Every); work_.remove_ && std::ranges::any_of(Items, &ItemOutcome::destinationCommitted_))
            {
                if (!remove(std::move(Items), Stop))
                    return false;
            }
            else
                settle(State, std::move(Items), std::move(Failure));
            Follow({{1, job_}, {2, "ack"}, {3, M.value(2).toInteger()}});
            return true;
        }

        void run(std::stop_token Stop)
        {
            if (job_.isEmpty() && ((work_.send_ && !send(Stop)) || !submit(Stop)))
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
        // 보내기와 원본 삭제는 이 PC가 한다.
        std::atomic_bool here_ = false, needed_ = false;
        bool orphan_ = false;
        storage::Locator folder_;
        QCborMap archive_;
        std::shared_ptr<std::vector<Sent>> sent_ = std::make_shared<std::vector<Sent>>();
        double bar_ = 0; // 끝난 단계 수와 지금 단계의 비율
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
        return std::ranges::any_of(trackers_, [&](const auto &One) {
            return One->Number() == Id && One->Submitted() && !One->Needed() && !One->Finished();
        });
    }

    bool PeerJobs::Here(const std::string &Id) const
    {
        return std::ranges::any_of(trackers_, [&](const auto &One) { return One->Number() == Id && One->Here(); });
    }

    bool PeerJobs::Needed(const std::string &Id) const
    {
        return std::ranges::any_of(trackers_, [&](const auto &One) { return One->Number() == Id && One->Needed() && !One->Finished(); });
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
