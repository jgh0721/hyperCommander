#include "stdafx.h"
#include "compareStorage.hpp"

/// 모듈
#include "session.hpp"
#include "commonLibs/remote/storage/computers.hpp"
#include "nativeArchive.hpp"
#include "commonLibs/document/documentSaveCoordinator.hpp"
#include <QScopeGuard>

/// 고유 라이브러리
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/remote/storageRoute.hpp"

namespace hc::compare
{
    bool RemotePath(const QString &Path)
    {
        return Path.startsWith("sftp:", Qt::CaseInsensitive) || Path.startsWith("hc:", Qt::CaseInsensitive);
    }

    QByteArray CompareCharset(const QString &Path)
    {
        if (!Path.startsWith("sftp:", Qt::CaseInsensitive)) return "UTF-8";
        const auto Id = Path.section('/', 2, 2);
        // Reuse one connection's codec while scanning a folder, without retaining profile data.
        thread_local QString LastId;
        thread_local QByteArray Charset;
        thread_local std::chrono::steady_clock::time_point Until;
        const auto Now = std::chrono::steady_clock::now();
        if (LastId != Id || Now >= Until) {
            LastId = Id;
            Until = Now + std::chrono::seconds(1);
            Charset = "UTF-8";
            for (auto Item : CompareProfiles()["items"].toArray())
                if (Item.toObject()["id"] == Id)
                    Charset = Item.toObject()["advanced"].toObject()["charset"].toString("UTF-8").toLatin1();
        }
        return Charset;
    }

    storage::Locator CompareLocation(const QString &Path)
    {
        if (RemotePath(Path)) {
            const auto At = remote::Parse(Path, CompareCharset(Path));
            if (!At) throw Failure("name.invalid");
            return *At;
        }
        return {Path.startsWith("//") || Path.startsWith("\\\\") ? storage::LocatorKind::Smb : storage::LocatorKind::Local,
                Path.toStdString()};
    }

    QString ComparePath(const QString &Path, const QString &Base)
    {
        if (RemotePath(Path)) return remote::Uri(CompareLocation(Path));
        return QDir::cleanPath(Base.isEmpty() ? QFileInfo(Path).absoluteFilePath() : QDir(Base).absoluteFilePath(Path));
    }

    QString CompareKey(const QString &Path)
    {
        if (!RemotePath(Path)) return QDir::cleanPath(QDir::fromNativeSeparators(Path)).toCaseFolded();
        auto Uri = ComparePath(Path);
        if (Uri.startsWith("sftp:")) return Uri;
        // Windows folds decoded names, not hexadecimal digits in the URI.
        return QString::fromUtf8(QByteArray::fromPercentEncoding(Uri.toUtf8())).toCaseFolded();
    }

    QString CompareDisplay(const QString &Path)
    {
        if (!RemotePath(Path)) return QDir::toNativeSeparators(Path);
        auto At = remote::Parse(Path, CompareCharset(Path));
        return At ? remote::Display(*At, CompareConnectionName(Path), CompareCharset(Path), true) : QObject::tr("잘못된 원격 위치");
    }

    QString CompareChild(const QString &Parent, const QString &Relative)
    {
        if (!RemotePath(Parent)) return QDir(Parent).filePath(Relative);
        auto At = CompareLocation(Parent);
        for (const auto &Name : Relative.split('/')) {
            auto Raw = remote::NameBytes(Name, At.nesting_.empty() ? CompareCharset(Parent) : QByteArray("UTF-8"));
            const auto Next = Raw ? remote::Child(At, *Raw) : std::nullopt;
            if (!Next) throw Failure("name.invalid");
            At = *Next;
        }
        return remote::Uri(At);
    }

    QString CompareParent(const QString &Path)
    {
        if (!RemotePath(Path)) return QFileInfo(Path).absolutePath();
        const auto Parent = remote::Parent(CompareLocation(Path));
        return Parent ? remote::Uri(*Parent) : Path;
    }

    namespace {
        QString Directory;
        std::shared_ptr<remote::Client> Shared;
        std::mutex ClientLock;
        void releaseClient() { std::lock_guard Guard(ClientLock); Shared.reset(); }
        QString config()
        {
            return Directory.isEmpty() ? defaults::ConfigDirectory(QCoreApplication::applicationDirPath()) : Directory;
        }
    }
    void InitializeCompareStorage(QString Config)
    {
        std::lock_guard Guard(ClientLock);
        if (Shared) throw Failure("CompareStorageInUse");
        Directory = std::move(Config);
    }

    storage::Result<storage::WriteReceipt> SaveCompareBytes(storage::IWritableStorage &Writer,
        storage::Locator At, storage::DestinationExpectation Expected, std::span<const std::byte> Bytes,
        storage::OperationContext Context)
    {
        if (At.kind_ != storage::LocatorKind::Plugin)
            return document::SaveDocumentBytes(Writer, At, Expected, Bytes, Context);
        Context.expectedWriteBytes_ = Bytes.size();
        auto Started = Writer.BeginWrite(At, Expected, Context);
        if (!Started.HasValue()) return Started.Failure();
        auto &Session = Started.Value();
        auto Abort = qScopeGuard([&] { Session->Abort(); });
        while (!Bytes.empty()) {
            auto Block = Bytes.first(std::min<std::size_t>(Bytes.size(), 1024 * 1024));
            auto Written = Session->Append(Block, Context);
            if (!Written.HasValue()) return Written.Failure();
            Bytes = Bytes.subspan(Block.size());
        }
        auto Committed = Session->Commit(Context);
        if (Committed.HasValue() && Committed.Value().destinationCommitted_) Abort.dismiss();
        return Committed;
    }

    void ObserveRemote(Snapshot &Source)
    {
        if (Source.entry_.locator_.kind_ == storage::LocatorKind::Plugin)
            Source.entry_.hints_["compareObserved"] = std::to_string(QDateTime::currentMSecsSinceEpoch());
    }

    std::optional<remote::SaveBaseline> CompareBaseline(const Snapshot &Source)
    {
        if (!Source.exists_ || Source.entry_.locator_.kind_ != storage::LocatorKind::Plugin) return {};
        const auto Found = Source.entry_.hints_.find("compareObserved");
        if (Found == Source.entry_.hints_.end()) throw Failure("MissingSaveBaseline");
        return remote::SaveBaseline{Source.RawHash(), Source.entry_.size_, QString::fromStdString(Found->second).toLongLong()};
    }

    QJsonObject CompareProfiles()
    {
        QFile File(defaults::SettingsFile(config()));
        if (!File.open(QIODevice::ReadOnly)) return {};
        return QJsonDocument::fromJson(File.readAll()).object()["connections"].toObject();
    }

    QString CompareConnectionName(const QString &Path)
    {
        const auto Id = Path.section('/', 2, 2);
        if (Path.startsWith("hc://")) {
            for (const auto &PC : remote::peer::Computers(config())) if (PC.id_ == Id) return PC.name_;
            return Id;
        }
        for (auto Item : CompareProfiles()["items"].toArray())
            if (Item.toObject()["id"] == Id) return Item.toObject()["name"].toString(Id);
        return Id;
    }

    QString CompareRemoteError(const QString &Code)
    {
        if (Code == "name.invalid") return QObject::tr("연결 ID 또는 원격 경로가 올바르지 않거나 저장된 연결이 삭제되었습니다.");
        if (Code == "peer.unknown" || Code.startsWith("profile.") || Code == "storage.unbound")
            return QObject::tr("저장된 연결을 찾을 수 없습니다. 연결 관리에서 확인하세요.");
        if (Code == "peer.scope" || Code == "file.denied" || Code == "admin.required" || Code == "save.denied")
            return QObject::tr("이 위치에 접근할 권한이 없습니다.");
        if (Code == "stream.stale" || Code == "save.changed" || Code == "ChangedDuringRead")
            return QObject::tr("원본이 바뀌었습니다. 파일을 다시 여세요.");
        if (Code == "auth.wait") return QObject::tr("연결을 인증하려면 비교 창에서 다시 여세요.");
        if (Code == "limit" || Code == "InputSizeLimit") return QObject::tr("비교할 항목 수나 파일 크기가 한도를 넘었습니다. 범위를 줄여 다시 시도하세요.");
        if (Code == "link.timeout" || Code == "Timeout") return QObject::tr("응답 시간이 초과되었습니다. 다시 시도하세요.");
        if (Code == "link.failed" || Code == "peer.lost") return QObject::tr("연결이 끊겼습니다. 다시 연결한 뒤 비교하세요.");
        if (Code == "peer.version" || Code == "protocol.version" || Code == "permission.unsupported")
            return QObject::tr("상대 PC에서 이 기능을 지원하지 않습니다. 양쪽의 프로그램 버전을 확인하세요.");
        return QObject::tr("원격 위치를 열지 못했습니다. 연결 상태를 확인하세요.");
    }

    std::shared_ptr<remote::Client> CompareClient()
    {
        std::lock_guard Guard(ClientLock);
        if (!Shared) {
            Shared = std::make_shared<remote::Client>(config());
            qAddPostRoutine(releaseClient);
        }
        return Shared;
    }

    remote::Endpoint CompareEndpoint(const storage::Locator &At)
    {
        const auto Uri = remote::Uri(At);
        if (Uri.isEmpty()) throw Failure("name.invalid");
        remote::Endpoint Server{CompareClient(), Uri.section('/', 2, 2)};
        Server.peer_ = Uri.startsWith("hc:");
        Server.charset_ = CompareCharset(Uri);
        return Server;
    }

    // The codec worker receives a verified private snapshot. It never sees a
    // connection or uses a member name as a Windows output path.
    class ArchiveInput final : public storage::IStorageProvider
    {
    public:
        ArchiveInput(storage::Locator At, std::shared_ptr<storage::IStorageProvider> Outer)
            : at_(std::move(At)), outer_(std::move(Outer)) {}
        storage::ProviderId Id() const override { return outer_->Id(); }
        storage::Task<storage::SupportDecision> Supports(storage::Operation, storage::OperationContext) override
        { return storage::Ready<storage::SupportDecision>(unsupported()); }
        storage::Task<std::unique_ptr<storage::IEntryCursor>> Enumerate(storage::Locator, storage::OperationContext) override
        { return storage::Ready<std::unique_ptr<storage::IEntryCursor>>(unsupported()); }
        storage::Task<storage::EntrySnapshot> Resolve(storage::Locator At, storage::OperationContext Context) override
        {
            using namespace storage;
            if (At != at_) return Ready<EntrySnapshot>(unsupported());
            if (local_) return Stat(entry_.id_, Context);
            Budget Limits;
            Limits.deadline_ = Context.deadline_;
            QFile File(directory_.filePath("0"));
            if (!directory_.isValid() || !File.open(QIODevice::WriteOnly | QIODevice::NewOnly))
                throw Failure("ArchiveTemporaryWriteFailed");
            auto Input = StreamFileSnapshot(QString::fromStdString(at_.root_), archiveCompareLimit, File, Limits);
            if (!File.flush()) throw Failure("ArchiveTemporaryWriteFailed");
            File.close();
            QJsonArray Chain;
            for (const auto &Hop : at_.nesting_) Chain.append(QString::fromStdString(Hop.entry_));
            auto Name = Chain.takeAt(Chain.size() - 1);
            const auto Output = directory_.filePath("member");
            const QJsonObject Operation{{"operation", "read-file"}, {"side", 0}, {"ordinal", Name}, {"destination", Output}};
            auto Reply = RunArchiveWorker({Input}, {}, {Chain, QJsonArray{}}, Limits, Operation, {}, &directory_);
            auto Local = CompareLocation(Output);
            auto Reader = CompareReader(Local);
            auto Source = Reader->Resolve(Local, Context).get();
            if (!Source.HasValue()) return Ready<EntrySnapshot>(Source.Failure());
            localId_ = Source.Value().id_;
            outerId_ = Input.entry_.id_;
            entry_ = Source.Value();
            entry_.locator_ = at_;
            entry_.locatorIsPath_ = false;
            entry_.name_ = Name.toString().section('/', -1).toStdString();
            entry_.id_ = {Id(), remote::Uri(at_).toStdString(), IdentityScope::NavigationSession,
                          ResourceRevision{Reply["sha256"].toString().toStdString()}};
            local_ = std::move(Reader);
            return Stat(entry_.id_, Context);
        }
        storage::Task<storage::EntrySnapshot> Stat(storage::ResourceId Id, storage::OperationContext Context) override
        {
            using namespace storage;
            if (!local_ || Id != entry_.id_) return Ready<EntrySnapshot>(unsupported());
            auto Current = outer_->Stat(outerId_, Context).get();
            if (!Current.HasValue()) return Ready<EntrySnapshot>(Current.Failure());
            if (Current.Value().id_.revision_ != outerId_.revision_)
                return Ready<EntrySnapshot>(Error{ErrorCategory::StaleRevision, "ChangedDuringRead"});
            return Ready<EntrySnapshot>(entry_);
        }
        storage::Task<std::shared_ptr<storage::IReadStream>> OpenRead(storage::ResourceId Id, storage::OperationContext Context) override
        {
            if (!local_ || Id != entry_.id_) return storage::Ready<std::shared_ptr<storage::IReadStream>>(unsupported());
            return local_->OpenRead(localId_, Context);
        }
    private:
        storage::Error unsupported() const { return {storage::ErrorCategory::Unsupported, "ArchiveEntryUnavailable"}; }
        storage::Locator at_;
        std::shared_ptr<storage::IStorageProvider> outer_, local_;
        QTemporaryDir directory_;
        storage::ResourceId outerId_, localId_;
        storage::EntrySnapshot entry_;
    };

    static remote::StorageRoute route(const storage::Locator &At, remote::Intent Access)
    {
        remote::Bindings Bindings;
        Bindings.endpoint_ = [&](QString Id) {
            remote::Endpoint Server{CompareClient(), Id};
            Server.charset_ = CompareCharset(QString::fromStdString(At.root_));
            return Server;
        };
        Bindings.archive_ = [](remote::Location Item, remote::Intent, const remote::StorageRoute &Outer) {
            return remote::StorageRoute{Item, std::make_shared<ArchiveInput>(Item, Outer.reader_)};
        };
        auto Result = remote::ResolveStorage(At, Access, {}, Bindings);
        if (!Result.HasValue()) throw Failure(Result.Failure().code_);
        return std::move(Result.Value());
    }

    std::shared_ptr<storage::IStorageProvider> CompareReader(const storage::Locator &At)
    {
        if (At.kind_ == storage::LocatorKind::Local || At.kind_ == storage::LocatorKind::Smb)
            return storage::MakeNativeReadProvider(At.kind_);
        return route(At, remote::Intent::Read).reader_;
    }

    std::shared_ptr<storage::IWritableStorage> CompareWriter(const storage::Locator &At, std::optional<remote::SaveBaseline> Original)
    {
        auto Target = route(At, remote::Intent::Write);
        if (Original && At.kind_ == storage::LocatorKind::Plugin)
            return remote::MakeWriter(CompareEndpoint(At), std::move(Original));
        return Target.writer_;
    }

    std::optional<storage::EntrySnapshot> CompareInspect(const QString &Path, const Budget &Limits)
    {
        Limits.Check();
        auto At = CompareLocation(Path);
        storage::OperationContext Context;
        Context.workerRead_ = true;
        Context.deadline_ = Limits.deadline_;
        if (At.kind_ == storage::LocatorKind::Archive) {
            auto Entry = CompareReader(At)->Resolve(At, Context).get();
            if (!Entry.HasValue()) throw Failure(Entry.Failure().code_);
            return Entry.Value();
        }
        auto Result = CompareWriter(At)->Inspect(At, Context);
        if (!Result.HasValue()) throw Failure(Result.Failure().code_);
        return std::move(Result.Value());
    }
}
