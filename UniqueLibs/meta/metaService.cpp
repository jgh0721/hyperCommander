#include "stdafx.h"
#include "metaService.hpp"
#include "compositeMetaStore.hpp"
#include "UniqueLibs/indexClient.hpp"
#include "UniqueLibs/indexEngine.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "tagHostPool.hpp"
#include "tagFields.hpp"
#include "UniqueLibs/fileBatchOperations.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/providerRegistry.hpp"
#include "pluginHost/pipeChannel.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <condition_variable>
#include <thread>
#include <vector>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcMetaService, "hc.MetaService")

namespace hc::meta
{
    namespace {
        using namespace std::chrono_literals;
        std::mutex sharedMutex;
        std::shared_ptr<Service> instance;
        QString configPath;
        bool stopping = false;

        Reply failed(QString Reason, ReadState State = ReadState::Error)
        {
            return {{State,{},0,{},std::move(Reason)}};
        }

        plugins::WinHandle openFile(const QString& Path)
        {
            return plugins::WinHandle(CreateFileW(reinterpret_cast<LPCWSTR>(filetools::NativePath(Path).utf16()),
                GENERIC_READ,FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
                FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        }

        bool revision(HANDLE File, Revision& Rev)
        {
            FILE_BASIC_INFO Basic{};
            LARGE_INTEGER Length{};
            if (GetFileType(File) != FILE_TYPE_DISK || !GetFileSizeEx(File,&Length)
                || !GetFileInformationByHandleEx(File,FileBasicInfo,&Basic,sizeof Basic)
                || (Basic.FileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))) return false;
            Rev = {Length.QuadPart,Basic.LastWriteTime.QuadPart,Basic.ChangeTime.QuadPart};
            return true;
        }

        struct Source {
            plugins::WinHandle file_, sidecar_;
            tag::ReadItem item_;
            filetools::Entry entry_;

            std::optional<Reply> Open(const QString& Path)
            {
                const auto Ext = QFileInfo(Path).suffix().toLower();
                if (tag::Versions(Ext,false).isEmpty()) return failed("tag-format",ReadState::Unsupported);
                file_ = openFile(Path);
                if (!file_.Valid() && GetLastError()==ERROR_ACCESS_DENIED) return failed("tag-denied",ReadState::Denied);
                auto& K = item_.key_;
                K.path_ = Path;
                if (!file_.Valid() || !revision(file_.Get(),K.rev_)) return failed("tag-open");
                entry_ = filetools::InspectOpened(Path,file_.Get());
                FILE_ID_INFO Id{};
                if (filetools::LocalFolder(Path) && GetFileInformationByHandleEx(file_.Get(),FileIdInfo,&Id,sizeof Id)) {
                    K.fileId_ = QByteArray(reinterpret_cast<const char*>(&Id.FileId),sizeof Id.FileId);
                    K.volumeSerial_ = Id.VolumeSerialNumber;
                    wchar_t Fs[32]{};
                    K.idSource_ = GetVolumeInformationByHandleW(file_.Get(),nullptr,0,nullptr,nullptr,nullptr,Fs,32)
                        && !_wcsicmp(Fs,L"ReFS") ? IdSource::Refs128 : IdSource::Ntfs128;
                }
                item_.input_ = {reinterpret_cast<uintptr_t>(file_.Get()),Ext};
                if (tag::Raw.Accepts(Ext)) {
                    for (const auto& Name : {Path.left(Path.lastIndexOf('.'))+".xmp",Path+".xmp"}) {
                        sidecar_ = openFile(Name);
                        if (!sidecar_.Valid()) {
                            if (GetLastError()==ERROR_FILE_NOT_FOUND) continue;
                            return failed("tag-sidecar");
                        }
                        if (!revision(sidecar_.Get(),K.sidecarRev_.emplace())) return failed("tag-sidecar");
                        item_.input_.sidecar_ = reinterpret_cast<uintptr_t>(sidecar_.Get());
                        break;
                    }
                }
                return {};
            }

            bool Current() const
            {
                Revision Rev;
                const auto& K = item_.key_;
                if (!revision(file_.Get(),Rev) || K.rev_ != Rev) return false;
                if (tag::Raw.Accepts(item_.input_.format_)) {
                    Source Check;
                    return !Check.Open(K.path_) && Check.item_.key_==K;
                }
                return true;
            }
        };

        struct Subscriber {
            Request request_;
            FieldScope scope_;
            std::stop_token stop_;
            quint64 generation_;
            std::promise<Reply> result_;
        };
        struct Job {
            QString path_, ticket_;
            FieldScope scope_;
            quint64 epoch_;
            std::vector<Subscriber> waiting_;
        };
        using Work = std::shared_ptr<Job>;
    }

    struct Service::State {
        QString database_;
        ServiceOptions options_;
        TagHostPool pool_;
        std::mutex mutex_, cacheMutex_;
        std::condition_variable_any ready_;
        QHash<QString,Work> jobs_;
        QList<Work> queue_;
        quint64 epoch_ = 0;
        Counters stats_;
        std::vector<std::jthread> workers_;

        State(QString Config, ServiceOptions Options)
            : database_(Options.memoryOnly_ ? QString{} : QDir(Config).filePath("meta/meta.db")), options_(std::move(Options)), pool_(options_.store_)
        {
            for (int I=0; I<qBound(1,options_.hosts_,4); ++I)
                workers_.emplace_back([this](std::stop_token Stop) { run(Stop); });
        }

        ~State()
        {
            for (auto& Worker : workers_) Worker.request_stop();
            ready_.notify_all();
            workers_.clear();
            for (const auto& J : queue_) finish(J,failed(error::Cancelled,ReadState::Miss));
        }

        bool active(const Work& J)
        {
            std::lock_guard Lock(mutex_);
            if (epoch_ == J->epoch_ && std::any_of(J->waiting_.begin(),J->waiting_.end(),
                [](const Subscriber& S) { return !S.stop_.stop_requested(); })) return true;
            // Retire under the same lock as the last-subscriber check. A new
            // tab must not join between this decision and finish() below.
            if (jobs_.value(J->ticket_)==J) jobs_.remove(J->ticket_);
            return false;
        }

        void finish(const Work& J, Reply Value, const Source* File = nullptr)
        {
            std::vector<Subscriber> Subscribers;
            {
                std::lock_guard Lock(mutex_);
                if (jobs_.value(J->ticket_) == J) jobs_.remove(J->ticket_);
                Subscribers.swap(J->waiting_);
                stats_.pending_ -= Subscribers.size();
                if (J->epoch_ != epoch_) Value = failed(error::Cancelled,ReadState::Miss);
                if (Value.cached_) ++stats_.hits_;
            }
            for (auto& S : Subscribers) {
                auto Out = Value;
                const auto& R = S.request_;
                if (S.stop_.stop_requested()) Out = failed(error::Cancelled,ReadState::Miss);
                else if (File && ((!R.identity_.isEmpty() && (R.identity_ != File->entry_.identity_
                    || R.size_ != File->entry_.size_ || R.modified_ != File->entry_.modified_))
                    || (R.revision_ && *R.revision_ != File->item_.key_.rev_)))
                    Out = failed("tag-changed",ReadState::Stale);
                if (!S.scope_.fields_.isEmpty())
                    Out.result_.fields_.removeIf([&](const auto& It) { return !S.scope_.fields_.contains(It.key())
                        && !(S.scope_.raw_ && It.key().startsWith("tag.raw.")); });
                Out.result_.generation_ = S.generation_;
                S.result_.set_value(std::move(Out));
            }
        }

        void run(std::stop_token Stop)
        {
            TagHostPool::Lane Lane;
            while (!Stop.stop_requested()) {
                QList<Work> Batch;
                {
                    std::unique_lock Lock(mutex_);
                    ready_.wait(Lock,Stop,[&] { return !queue_.isEmpty(); });
                    if (Stop.stop_requested()) return;
                    if (queue_.size() < limits::Files)
                        ready_.wait_for(Lock,Stop,1ms,[&] { return queue_.size() >= limits::Files; });
                    while (!queue_.isEmpty() && Batch.size() < limits::Files) Batch.append(queue_.takeFirst());
                }
                if (Batch.isEmpty()) continue;
                try { process(Lane,Batch,Stop); }
                catch (...) { for (const auto& J : Batch) finish(J,failed("tag-exception")); }
            }
        }

        void process(TagHostPool::Lane& Lane, const QList<Work>& Batch, std::stop_token Stop)
        {
            const auto Options = tag::BuiltinTagOptions();
            if (!Options) {
                for (const auto& J : Batch) finish(J,failed("tag-package"));
                return;
            }
            const auto Engine = QString::fromStdString(Options->approval_.reviewed_.sha256_);
            SqliteMetaStore Store(database_,Engine,options_.store_);
            std::vector<Source> Files(Batch.size());
            QList<int> Indices;
            QList<FileKey> Keys;
            for (int I=0; I<Batch.size(); ++I) {
                const auto& J = Batch[I];
                if (!active(J) || Stop.stop_requested()) finish(J,failed(error::Cancelled,ReadState::Miss));
                else if (auto Failure = Files[I].Open(J->path_)) finish(J,*Failure);
                else {
                    Keys.append(Files[I].item_.key_);
                    Indices.append(I);
                }
            }
            if (Keys.isEmpty()) return;
            CompositeMetaStore Router(Store, database_, options_.indexPipe_.value_or(index::SelectedPipeName()), options_.memoryOnly_);
            QList<ReadResult> Hits(Keys.size());
            // Subscribers joining after dispatch can only join the same projection.
            QHash<QString, QList<int>> Groups;
            for (int N = 0; N < Keys.size(); ++N) {
                const auto& J = Batch[Indices[N]];
                Groups[J->ticket_.mid(J->path_.size())].append(N);
            }
            for (const auto& Group : std::as_const(Groups)) {
                QList<FileKey> Inputs;
                for (const auto N : Group) Inputs.append(Keys[N]);
                auto Scope = Batch[Indices[Group.first()]]->scope_;
                if (Scope.fields_.isEmpty()) Scope.raw_ = true;
                const auto Results = Router.ReadBatch(Inputs, Scope, Stop);
                for (int At = 0; At < Group.size(); ++At) Hits[Group[At]] = Results[At];
            }
            QList<int> Misses;
            QList<tag::ReadItem> Items;
            for (int N=0; N<Hits.size(); ++N) {
                const auto I = Indices[N];
                const auto& Hit = Hits[N];
                if (!active(Batch[I])) finish(Batch[I],failed(error::Cancelled,ReadState::Miss));
                else if (Hit.state_==ReadState::Denied) finish(Batch[I], failed("tag-denied", ReadState::Denied));
                else if (Hit.state_==ReadState::Hit || (Hit.state_==ReadState::Unsupported && Hit.errorCode_=="tag-format")
                    || (Hit.state_==ReadState::Error && Hit.errorCode_==error::Crash))
                    finish(Batch[I],Files[I].Current() && Service::Current(Keys[N]) ? Reply{Hit,true} : failed("tag-changed",ReadState::Stale),&Files[I]);
                else {
                    Misses.append(I);
                    Items.append(Files[I].item_);
                }
            }
            if (Items.isEmpty()) return;
            // A shared IPC may only stop when its last interested tab has gone.
            // Retire the keys before requesting cancellation so a new tab cannot
            // subscribe to an already cancelled read.
            std::stop_source Call;
            std::stop_callback Shutdown(Stop,[&] { Call.request_stop(); });
            const auto Cancel = [&] {
                std::lock_guard Lock(mutex_);
                for (const auto I : Misses) {
                    const auto& J = Batch[I];
                    if (J->epoch_ != epoch_) continue;
                    for (const auto& S : J->waiting_) if (!S.stop_.stop_requested()) return;
                }
                for (const auto I : Misses) {
                    const auto& J = Batch[I];
                    if (jobs_.value(J->ticket_)==J) jobs_.remove(J->ticket_);
                }
                Call.request_stop();
            };
            std::vector<std::stop_token> Tokens;
            {
                std::lock_guard Lock(mutex_);
                for (const auto I : Misses) for (const auto& S : Batch[I]->waiting_)
                    if (S.stop_.stop_possible() && std::find(Tokens.begin(),Tokens.end(),S.stop_)==Tokens.end())
                        Tokens.push_back(S.stop_);
            }
            using Callback = std::stop_callback<decltype(Cancel)>;
            std::vector<std::unique_ptr<Callback>> Watch;
            for (const auto& Token : Tokens) Watch.push_back(std::make_unique<Callback>(Token,Cancel));
            storage::OperationContext Context;
            Context.stopToken_ = Call.get_token();
            Context.deadline_ = std::chrono::steady_clock::now() + 5s + Items.size()*5s;
            Context.progress_ = options_.progress_;
            const auto Read = pool_.Read(Lane,*Options,Items,Context,database_,[&](quint32 Id) {
                { std::lock_guard Lock(mutex_); ++stats_.started_; }
                if (options_.started_) options_.started_(Id);
            });
            Watch.clear();
            { std::lock_guard Lock(mutex_); stats_.ipc_ += Read.ipc_; }
            // A clear waits for a pending write or invalidates its epoch first.
            // Never hold the request queue mutex across SQLite I/O.
            std::unique_lock CacheLock(cacheMutex_);
            QList<ReadResult> Save;
            QList<Reply> Replies;
            const bool Valid = tag::BuiltinTagOptions().has_value();
            for (int N=0; N<Misses.size(); ++N) {
                const auto I = Misses[N];
                Reply R{Read.results_[N],false,false,Read.calls_,Read.initialized_,Read.released_};
                if (!Valid || !active(Batch[I]) || Stop.stop_requested()) R = failed(error::Cancelled,ReadState::Miss);
                else if (!Files[I].Current() || R.result_.errorCode_=="tag-changed") R = failed("tag-changed",ReadState::Stale);
                else if (R.result_.state_==ReadState::Hit ||
                    (R.result_.state_==ReadState::Unsupported && R.result_.errorCode_=="tag-format")) Save.append(R.result_);
                Replies.append(R);
            }
            const bool Stored = !options_.memoryOnly_ && !Save.isEmpty() && Store.PutBatch(Save).HasValue();
            CacheLock.unlock();
            for (int N=0; N<Misses.size(); ++N) {
                const auto I = Misses[N];
                auto& R = Replies[N];
                R.stored_ = Stored && (R.result_.state_==ReadState::Hit ||
                    (R.result_.state_==ReadState::Unsupported && R.result_.errorCode_=="tag-format"));
                if (R.stored_ && !Files[I].Current()) R = failed("tag-changed",ReadState::Stale);
                finish(Batch[I],R,&Files[I]);
            }
        }
    };

    Service::Service(QString Config, ServiceOptions Options)
        : state_(std::make_unique<State>(std::move(Config),std::move(Options))) {}
    Service::~Service() = default;

    std::shared_ptr<Service> Service::Shared(const QString& Config, const QJsonObject& Tags)
    {
        std::shared_ptr<Service> Old;
        std::lock_guard Lock(sharedMutex);
        if (stopping || Config.isEmpty()) return {};
        ServiceOptions Options;
        if (index::SearchEngine() == "everything") Options.indexPipe_ = QString{};
        Options.store_ = StoreOptions::FromCache(Tags["cache"].toObject());
        const auto& Store = Options.store_;
        Options.hosts_ = Tags["engine"].toObject()["hosts"].toInt(Options.hosts_);
        const auto Changed = [&] {
            const auto& Current = instance->state_->options_;
            return Current.indexPipe_ != Options.indexPipe_ || Current.hosts_ != Options.hosts_ || Current.store_.capacity_ != Store.capacity_
                || Current.store_.missingDays_ != Store.missingDays_ || Current.store_.offlineDays_ != Store.offlineDays_
                || Current.store_.thumbnails_ != Store.thumbnails_;
        };
        if (!instance || configPath != Config || (!Tags.isEmpty() && Changed())) {
            Old = std::move(instance);
            if (Old) Old->Invalidate();
            instance = std::make_shared<Service>(Config,Options);
            configPath = Config;
        }
        return instance;
    }

    StoreResult Service::ClearCache()
    {
        std::lock_guard Lock(state_->cacheMutex_);
        Invalidate();
        CompositeMetaStore::Forget(state_->database_);
        return SqliteMetaStore(state_->database_,{},state_->options_.store_).Clear();
    }

    StoreResult Service::MaintainCache()
    {
        if (!QFileInfo::exists(state_->database_)) return storage::Unit{};
        return SqliteMetaStore(state_->database_,{},state_->options_.store_).Maintain(QDateTime::currentSecsSinceEpoch(),true);
    }

    void Service::ReleaseIdle()
    {
        std::shared_ptr<Service> Old;
        {
            std::lock_guard Lock(sharedMutex);
            Old=std::move(instance);
        }
        if (Old) Old->Invalidate();
    }

    void Service::Shutdown()
    {
        std::shared_ptr<Service> Old;
        {
            std::lock_guard Lock(sharedMutex);
            stopping = true;
            Old = std::move(instance);
        }
        if (Old) {
            Old->Invalidate();
            for (auto& Worker : Old->state_->workers_) Worker.request_stop();
            Old->state_->ready_.notify_all();
        }
    }

    QList<Service::Ticket> Service::RequestBatch(const QList<Request>& Files, const FieldScope& Scope,
        std::stop_token Stop, quint64 Generation)
    {
        QList<Ticket> Result;
        auto& S = *state_;
        {
            std::lock_guard Lock(S.mutex_);
            for (const auto& R : Files) {
                Subscriber Sub{R,Scope,Stop,Generation};
                Result.append(Sub.result_.get_future().share());
                if (Stop.stop_requested() || S.stats_.pending_ >= MaxPending) {
                    Sub.result_.set_value(failed(Stop.stop_requested() ? error::Cancelled : "tag-budget",ReadState::Miss));
                    continue;
                }
                const auto Path = QDir::cleanPath(QDir::fromNativeSeparators(R.path_));
                auto Key = Path + QChar::Null + QString::fromUtf8(QJsonDocument(QJsonArray::fromStringList(Scope.fields_)).toJson(QJsonDocument::Compact))
                    + (Scope.raw_ ? "r" : "") + (Scope.art256_ ? "a" : "");
                // A full read already in flight can serve projected subscribers.
                // Never allow a full read to join a partial index lookup.
                if (!Scope.fields_.isEmpty() && !Scope.art256_) {
                    const auto Full = Path + QChar::Null + "[]";
                    if (S.jobs_.contains(Full)) Key = Full;
                }
                auto& J = S.jobs_[Key];
                if (!J) {
                    J = std::make_shared<Job>();
                    J->path_ = Path;
                    J->ticket_ = Key;
                    J->scope_ = Scope;
                    J->epoch_ = S.epoch_;
                    S.queue_.append(J);
                } else ++S.stats_.merged_;
                J->waiting_.push_back(std::move(Sub));
                ++S.stats_.pending_;
            }
        }
        S.ready_.notify_all();
        return Result;
    }

    bool Service::Current(const FileKey& Key)
    {
        Source File;
        return Key.IsValid() && !File.Open(Key.path_) && File.item_.key_ == Key;
    }

    QStringList Service::RawFields() const
    {
        const auto Options = tag::BuiltinTagOptions();
        if (!Options) return {};
        return SqliteMetaStore(state_->database_,QString::fromStdString(Options->approval_.reviewed_.sha256_),
            state_->options_.store_).RawFields();
    }

    Service::Result Service::Build(const QString& Folder, const QStringList& Fields, const QVector<Entry>& Entries,
        std::stop_token Stop)
    {
        Result Output;
        quint64 Epoch;
        { std::lock_guard Lock(state_->mutex_); Epoch = state_->epoch_; }
        QStringList Projection;
        for (const auto& Id : Fields) if (columns::IsTagField(Id)) Projection.append(Id);
        auto Keys = Projection;
        if (Keys.removeAll("tag.resolution"))
            Keys += QStringList{"tag.photo.width","tag.photo.height","tag.video.width","tag.video.height"};
        const auto Options = tag::BuiltinTagOptions();
        if (Options && !Keys.isEmpty() && !Stop.stop_requested()) {
            const auto Pipe = state_->options_.indexPipe_.value_or(index::SelectedPipeName());
            SqliteMetaStore Store(state_->database_,QString::fromStdString(Options->approval_.reviewed_.sha256_),state_->options_.store_);
            CompositeMetaStore Router(Store, state_->database_, Pipe, state_->options_.memoryOnly_);
            QList<FileKey> Files;
            QList<int> Rows;
            const auto Flush = [&] {
                if (Files.isEmpty()) return;
                const auto Results = Router.ReadBatch(Files, {Keys}, Stop);
                for (int N = 0; N < Results.size(); ++N) {
                    const auto& R = Results[N];
                    if (R.state_ == ReadState::Denied || (R.state_ == ReadState::Hit && Current(Files[N])))
                        Output.values_.insert(Rows[N], columns::TagCells(R, Projection));
                }
                Files.clear();
                Rows.clear();
            };
            for (int I = 0; I < Entries.size() && !Stop.stop_requested(); ++I) {
                if (Entries[I].name_.isEmpty()) continue;
                Source File;
                if (const auto Failure = File.Open(QDir(Folder).filePath(Entries[I].name_))) {
                    if (Failure->result_.state_ == ReadState::Denied)
                        Output.values_.insert(I, columns::TagCells(Failure->result_, Projection));
                    continue;
                }
                const auto& Key = File.item_.key_;
                const auto& Rev = Entries[I].revision_;
                if (Rev.size_ != quint64(Key.rev_.size_) || Rev.modified_ != Key.rev_.mtime_/10000-11644473600000LL) continue;
                Files.append(Key);
                Rows.append(I);
                if (Files.size() == limits::Files) Flush();
            }
            if (!Stop.stop_requested()) Flush();
        }
        { std::lock_guard Lock(state_->mutex_); if (Epoch != state_->epoch_) Output.values_.clear(); }
        if (Stop.stop_requested()) return {};
        for (int I=0; I<Entries.size(); ++I) if (!Output.values_.contains(I)) Output.misses_.append(I);
        return Output;
    }

    void Service::Invalidate()
    {
        std::lock_guard Lock(state_->mutex_);
        ++state_->epoch_;
        state_->jobs_.clear();
    }

    Service::Counters Service::Stats() const
    {
        std::lock_guard Lock(state_->mutex_);
        return state_->stats_;
    }
}
