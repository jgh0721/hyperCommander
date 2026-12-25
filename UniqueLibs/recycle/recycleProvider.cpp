#include "stdafx.h"
#include "recycleProvider.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/nativeFilePath.hpp"
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "UniqueLibs/storageProviders.hpp"

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QMap>
#include <QSet>
#include <sddl.h>
#include <shlobj.h>
#include <future>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcRecycleJob, "hc.recycle.job")

namespace hc::recycle
{
    using namespace hc::storage;
    using namespace hc::operations;
    namespace
    {
        std::wstring native(const QString& Path) { return hc::storage::native::FilePath(Path).toStdWString(); }
        QString pathOf(const EntrySnapshot& Entry) { return QDir::toNativeSeparators(QString::fromStdString(Entry.locator_.root_)); }
        QString keyOf(const QString& Path) { return QDir::toNativeSeparators(Path).toCaseFolded(); }
        // 삭제한 항목 자체인가( 그 안의 파일이 아니라 ).
        bool isRoot(const EntrySnapshot& Entry)
        {
            return Entry.locator_.kind_ == LocatorKind::Local && Entry.locator_.nesting_.empty() && Locate(pathOf(Entry)).kind_ == Place::Kind::Item;
        }
        bool missing(const QString& Path)
        {
            if (GetFileAttributesW(native(Path).c_str()) != INVALID_FILE_ATTRIBUTES) return false;
            const auto Code = GetLastError();
            return Code == ERROR_FILE_NOT_FOUND || Code == ERROR_PATH_NOT_FOUND;
        }
        bool removeFile(const QString& Path)
        {
            const auto Target = native(Path);
            if (DeleteFileW(Target.c_str())) return true;
            const auto Code = GetLastError();
            if (Code == ERROR_FILE_NOT_FOUND || Code == ERROR_PATH_NOT_FOUND) return true;
            if (Code != ERROR_ACCESS_DENIED) return false;
            // 셸은 $I 를 숨김 · 시스템으로 만들기도 한다. 읽기 전용만 지우기를 막는다.
            const auto Attributes = GetFileAttributesW(Target.c_str());
            return Attributes != INVALID_FILE_ATTRIBUTES && Attributes & FILE_ATTRIBUTE_READONLY
                && SetFileAttributesW(Target.c_str(), Attributes & ~DWORD(FILE_ATTRIBUTE_READONLY)) && DeleteFileW(Target.c_str());
        }

        std::mutex SessionLock;
        QHash<QString, std::weak_ptr<hc::permissions::DirectoryElevationSession>> Sessions;
        std::shared_ptr<hc::permissions::DirectoryElevationSession> sessionFor(const QString& Volume)
        {
            std::lock_guard Lock(SessionLock);
            return Sessions.value(keyOf(Volume)).lock();
        }

        std::mutex SummaryLock;
        QHash<QString, ViewSummary> Summaries;

        class PageCursor final : public IEntryCursor
        {
        public:
            PageCursor(std::vector<EntrySnapshot> Entries, ProviderId Id) : entries_(std::move(Entries)), id_(std::move(Id)) {}
            Task<EntryPage> Next(std::size_t MaxItems, OperationContext Context) override
            {
                if (const auto Failure = Context.Check(id_)) return Ready<EntryPage>(*Failure);
                EntryPage Page;
                const auto End = std::min(entries_.size(), next_ + std::max<std::size_t>(1, MaxItems));
                Page.entries_.assign(std::make_move_iterator(entries_.begin() + next_), std::make_move_iterator(entries_.begin() + End));
                next_ = End; Page.end_ = next_ == entries_.size();
                return Ready<EntryPage>(std::move(Page));
            }
        private:
            std::vector<EntrySnapshot> entries_;
            ProviderId id_;
            std::size_t next_ = 0;
        };

        template<class T, class F> Task<T> run(F Work, bool Inline)
        {
            return Inline ? Ready<T>(Work()) : std::async(std::launch::async, std::move(Work));
        }

        // 로컬 공급자에 그대로 넘기고, 휴지통 항목의 이름만 원래 이름으로 바꾼다.
        class Provider : public IStorageProvider, public std::enable_shared_from_this<Provider>
        {
        public:
            Provider() : inner_(MakeNativeReadProvider(LocatorKind::Local)) {}
            std::vector<PresentationColumn> Columns() const override { return inner_->Columns(); }
            ProviderId Id() const override { return inner_->Id(); }
            bool SupportsParallelReads() const override { return inner_->SupportsParallelReads(); }
            bool SupportsFreshEnumerationMetadata() const override { return inner_->SupportsFreshEnumerationMetadata(); }
            ProviderCapabilities Capabilities() const override { return inner_->Capabilities(); }
            Task<CopyExtras> CopyExtrasAt(Locator At, OperationContext Context) override { return inner_->CopyExtrasAt(std::move(At), Context); }
            Task<SupportDecision> Supports(Operation Request, OperationContext Context) override { return inner_->Supports(Request, Context); }
            Task<std::unique_ptr<IEntryCursor>> Enumerate(Locator At, OperationContext Context) override { return inner_->Enumerate(std::move(At), Context); }
            Task<EntrySnapshot> Stat(ResourceId Resource, OperationContext Context) override
            {
                const bool Inline = Context.workerRead_;
                return run<EntrySnapshot>([Self = shared_from_this(), Resource = std::move(Resource), Context]() mutable {
                    Context.workerRead_ = true;
                    auto Value = Self->inner_->Stat(std::move(Resource), Context).get();
                    if (Value.HasValue()) Self->rename(Value.Value());
                    return Value;
                }, Inline);
            }
            Task<std::shared_ptr<IReadStream>> OpenRead(ResourceId Resource, OperationContext Context) override { return inner_->OpenRead(std::move(Resource), Context); }
            bool UsesOrderedReads() const override { return inner_->UsesOrderedReads(); }
            Task<Unit> PrepareReadBatch(std::vector<EntrySnapshot> Entries, OperationContext Context) override { return inner_->PrepareReadBatch(std::move(Entries), Context); }
            Task<Unit> FinishReadBatch(OperationContext Context) override { return inner_->FinishReadBatch(Context); }
            Task<std::optional<ContentProducer>> PrepareContent(ResourceId Resource, OperationContext Context) override { return inner_->PrepareContent(std::move(Resource), Context); }
            Task<EntrySnapshot> Resolve(Locator At, OperationContext Context) override
            {
                const bool Inline = Context.workerRead_;
                return run<EntrySnapshot>([Self = shared_from_this(), At = std::move(At), Context]() mutable {
                    Context.workerRead_ = true;
                    auto Value = Self->inner_->Resolve(std::move(At), Context).get();
                    if (Value.HasValue()) Self->rename(Value.Value());
                    return Value;
                }, Inline);
            }
        protected:
            virtual void rename(EntrySnapshot& Entry) const
            {
                if (!isRoot(Entry)) return;
                const auto Info = InfoPath(pathOf(Entry));
                Describe(Entry, Info.isEmpty() ? std::nullopt : ReadInfo(Info));
            }
            std::shared_ptr<IStorageProvider> inner_;
        };

        // 관리자 권한 도우미가 읽은 목록. 이름표와 작업은 일반 권한의 공급자에 묶인다.
        class ElevatedReader final : public Provider
        {
        public:
            explicit ElevatedReader(std::shared_ptr<hc::permissions::DirectoryElevationSession> Session) : session_(std::move(Session)) {}
            Task<std::unique_ptr<IEntryCursor>> Enumerate(Locator At, OperationContext Context) override
            { return Ready<std::unique_ptr<IEntryCursor>>(session_->Enumerate(QString::fromStdString(At.root_), Context, inner_)); }
        private:
            std::shared_ptr<hc::permissions::DirectoryElevationSession> session_;
        };

        class ListProvider final : public Provider
        {
        public:
            explicit ListProvider(bool Others) : others_(Others) {}
            Task<std::unique_ptr<IEntryCursor>> Enumerate(Locator At, OperationContext Context) override
            {
                const auto Path = QDir::toNativeSeparators(QString::fromStdString(At.root_));
                const bool Everywhere = IsShellBin(At);
                const auto Here = Everywhere || At.kind_ != LocatorKind::Local || !At.nesting_.empty() ? Place{} : Locate(Path);
                if (!Everywhere && !(others_ ? Here.kind_ == Place::Kind::Root || Here.kind_ == Place::Kind::User : Here.IsView()))
                    return Provider::Enumerate(std::move(At), Context);
                const bool Inline = Context.workerRead_;
                return run<std::unique_ptr<IEntryCursor>>([Self = std::static_pointer_cast<ListProvider>(shared_from_this()), Everywhere, Here, Context]() mutable {
                    Context.workerRead_ = true;
                    return Self->list(Everywhere, Here, Context);
                }, Inline);
            }
        private:
            Result<std::unique_ptr<IEntryCursor>> list(bool Everywhere, const Place& Here, const OperationContext& Context) const
            {
                ViewSummary Summary;
                std::vector<EntrySnapshot> Entries;
                std::optional<Error> First;
                bool Read = false;
                for (const auto& Volume : Everywhere ? BinVolumes() : QStringList{Here.volume_}) {
                    const auto Session = others_ ? sessionFor(Volume) : nullptr;
                    const auto Elevated = Session ? std::make_shared<ElevatedReader>(Session) : nullptr;
                    if (Elevated) Summary.elevated_ = true;
                    for (const auto& Folder : others_ ? otherFolders(Volume) : QStringList{OwnFolder(Volume)}) {
                        if (const auto Failure = Context.Check(Id())) return *Failure;
                        auto Items = ReadFolder(Elevated ? static_cast<IStorageProvider&>(*Elevated) : *inner_, Folder, Context);
                        // 폴더가 없으면 아직 아무것도 지우지 않은 것이다. 드라이브까지 없으면 빈 휴지통으로 보이지 않게 한다.
                        if (Items.HasValue() && !Items.Value().exists_ && missing(Volume)) Items = Error{ErrorCategory::NotFound, "win32:" + std::to_string(ERROR_PATH_NOT_FOUND), Id()};
                        if (!Items.HasValue()) {
                            if (Items.Failure().category_ == ErrorCategory::Cancelled) return Items.Failure();
                            // 드라이브 하나가 빠졌거나 막혀도 나머지는 보여 준다.
                            ++Summary.unreadable_; if (!First) First = Items.Failure();
                            continue;
                        }
                        Read = true;
                        if (Items.Value().exists_) Summary.folders_.append(Folder);
                        Summary.unknown_ += Items.Value().unknown_;
                        const auto Owner = others_ ? accountName(LeafName(Folder)) : QString{};
                        for (auto& Item : Items.Value().items_) {
                            if (!Owner.isEmpty()) Item.entry_.hints_[OwnerHint] = Owner.toStdString();
                            Entries.push_back(std::move(Item.entry_));
                        }
                    }
                }
                // 다른 사용자의 폴더가 막힌 것은 오류가 아니라 권한을 물을 자리다. 화면이 unreadable_ 로 안내한다.
                if (!Read && First && !(others_ && First->category_ == ErrorCategory::AccessDenied)) return *First;
                Summary.items_ = int(Entries.size());
                {
                    std::lock_guard Lock(SummaryLock);
                    Summaries.insert(keyOf(Everywhere ? QString::fromLatin1(ShellLocation) : Here.RootPath()) + (others_ ? "|others" : ""), Summary);
                }
                return std::unique_ptr<IEntryCursor>(std::make_unique<PageCursor>(std::move(Entries), Id()));
            }
            static QStringList otherFolders(const QString& Volume)
            {
                QStringList Folders;
                const auto Root = Volume + (Volume.endsWith(u'\\') ? "" : "\\") + QStringLiteral("$Recycle.Bin");
                WIN32_FIND_DATAW Found{};
                const auto Search = FindFirstFileW((native(Root) + L"\\S-1-*").c_str(), &Found);
                if (Search == INVALID_HANDLE_VALUE) return Folders;
                const auto Close = qScopeGuard([&] { FindClose(Search); });
                do {
                    const auto Name = QString::fromWCharArray(Found.cFileName);
                    if (Found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY && !(Found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
                        && Name.compare(CurrentSid(), Qt::CaseInsensitive) != 0) Folders.append(Root + u'\\' + Name);
                } while (FindNextFileW(Search, &Found));
                return Folders;
            }
            static QString accountName(const QString& Sid)
            {
                static std::mutex Lock; static QHash<QString, QString> Names;
                std::lock_guard Guard(Lock);
                if (const auto It = Names.constFind(Sid); It != Names.cend()) return *It;
                auto Text = Sid;
                PSID Value = nullptr;
                if (ConvertStringSidToSidW(reinterpret_cast<LPCWSTR>(Sid.utf16()), &Value)) {
                    const auto Free = qScopeGuard([&] { LocalFree(Value); });
                    wchar_t Name[256]{}, Domain[256]{}; DWORD NameSize = 256, DomainSize = 256; SID_NAME_USE Use{};
                    if (LookupAccountSidW(nullptr, Value, Name, &NameSize, Domain, &DomainSize, &Use)) Text = QString::fromWCharArray(Name);
                }
                Names.insert(Sid, Text);
                return Text;
            }
            bool others_ = false;
        };

        // 작업 하나가 쓰는 이름표. 이름이 같은 항목은 여기서 이미 서로 다른 출력 이름을 받는다.
        class JobReader final : public Provider
        {
        public:
            Result<EntrySnapshot> Bind(EntrySnapshot Entry, const QString& Name)
            {
                names_.insert(keyOf(pathOf(Entry)), Name.toStdString());
                Entry.name_ = Name.toStdString();
                return BindNativeSnapshot(*inner_, std::move(Entry));
            }
        protected:
            void rename(EntrySnapshot& Entry) const override
            {
                if (const auto It = names_.constFind(keyOf(pathOf(Entry))); It != names_.cend()) Entry.name_ = *It;
            }
        private:
            QHash<QString, std::string> names_;
        };

        struct JobItem { QString contentPath_, infoPath_; };
        // 항목 하나가 끝날 때마다, 그리고 작업이 끝날 때 한 번 더 뒷정리를 한다.
        // 어디서 멈춰도 파일은 $R 이나 새 위치 중 한 곳에 온전히 남고, 늦게 지워지는 것은 $I 뿐이다.
        class Cleanup
        {
        public:
            explicit Cleanup(std::vector<JobItem> Items) { for (auto& Item : Items) items_.insert(keyOf(Item.contentPath_), std::move(Item)); }
            void Gone(const QString& ContentPath)
            {
                // items_ 는 만든 뒤 바뀌지 않는다.
                const auto It = items_.constFind(keyOf(ContentPath));
                if (It == items_.cend() || It->infoPath_.isEmpty()) return;
                if (!removeFile(It->infoPath_)) qCWarning(lcRecycleJob) << "휴지통 기록을 지우지 못함" << It->infoPath_ << GetLastError();
            }
            // 권한 때문에 막힌 이름 변경은 관리자 권한 도우미가 대신한다. 끝난 뒤 새 위치를 파일 번호로 찾는다.
            void Refused(const QString& Path)
            {
                const auto File = CreateFileW(native(Path).c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
                if (File == INVALID_HANDLE_VALUE) return;
                // FileIdInfo( Windows 8 ABI ). 제품의 미리 컴파일된 헤더는 더 오래된 NTDDI 를 쓴다.
                struct { ULONGLONG VolumeSerialNumber; FILE_ID_128 FileId; } Info{};
                const bool Known = GetFileInformationByHandleEx(File, static_cast<FILE_INFO_BY_HANDLE_CLASS>(18), &Info, sizeof(Info));
                CloseHandle(File);
                if (!Known) return;
                std::lock_guard Lock(lock_); refused_.insert(Path, Info.FileId);
            }
            void Finish()
            {
                std::lock_guard Lock(lock_);
                QStringList Folders;
                for (auto It = refused_.cbegin(); It != refused_.cend(); ++It) if (missing(It.key())) inherit(It.key(), It.value());
                refused_.clear();
                for (const auto& Item : std::as_const(items_)) {
                    const auto Folder = ParentFolder(Item.contentPath_);
                    if (!Folders.contains(Folder)) Folders.append(Folder);
                    if (!Item.infoPath_.isEmpty() && missing(Item.contentPath_)) removeFile(Item.infoPath_);
                }
                NotifyShell(Folders);
            }
        private:
            static void inherit(const QString& Old, const FILE_ID_128& Id)
            {
                const auto Volume = CreateFileW(native(Locate(Old).volume_).c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
                if (Volume == INVALID_HANDLE_VALUE) return;
                FILE_ID_DESCRIPTOR Target{}; Target.dwSize = sizeof(Target); Target.Type = static_cast<FILE_ID_TYPE>(2);
                static_assert(sizeof(Target.ObjectId) == sizeof(Id)); memcpy(&Target.ObjectId, &Id, sizeof(Id));   // ExtendedFileId 와 같은 자리
                const auto File = OpenFileById(Volume, &Target, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT);
                CloseHandle(Volume);
                if (File == INVALID_HANDLE_VALUE) return;
                std::vector<wchar_t> Name(32768);
                const auto Length = GetFinalPathNameByHandleW(File, Name.data(), DWORD(Name.size()), FILE_NAME_NORMALIZED);
                CloseHandle(File);
                if (!Length || Length >= Name.size()) return;
                auto Path = QString::fromWCharArray(Name.data(), int(Length));
                if (Path.startsWith(QStringLiteral("\\\\?\\")) && Path.size() > 6 && Path[5] == u':') Path.remove(0, 4);
                if (Locate(Path).kind_ != Place::Kind::None) return;
                if (const auto Code = InheritPermissions(Path)) qCWarning(lcRecycleJob) << "되돌린 항목의 권한을 상속하지 못함" << Path << Code;
            }
            std::mutex lock_;
            QHash<QString, JobItem> items_;
            QHash<QString, FILE_ID_128> refused_;
        };

        class Writer final : public IWritableStorage
        {
        public:
            Writer(std::shared_ptr<IStorageProvider> Reader, std::shared_ptr<Cleanup> Items)
                : inner_(MakeNativeWritableStorage(LocatorKind::Local, std::move(Reader))), cleanup_(std::move(Items)) {}
            ProviderId Id() const override { return inner_->Id(); }
            std::shared_ptr<MutationScope> CreateMutationScope() const override { return inner_->CreateMutationScope(); }
            Result<SupportDecision> Supports(Mutation Operation, Locator At, OperationContext Context) override { return inner_->Supports(Operation, std::move(At), Context); }
            Result<std::optional<EntrySnapshot>> Inspect(Locator At, OperationContext Context) override { return inner_->Inspect(std::move(At), Context); }
            Result<Unit> PatchMetadata(EntrySnapshot Entry, MetadataPatch Patch, OperationContext Context) override { return inner_->PatchMetadata(std::move(Entry), Patch, Context); }
            // 휴지통 안에 새로 쓰지 않는다. 원본 쪽 쓰기 계층일 뿐이다.
            Result<std::unique_ptr<IWriteSession>> BeginWrite(Locator, DestinationExpectation, OperationContext) override
            { return Error{ErrorCategory::Unsupported, "recycle-write-denied", Id()}; }
            Result<Unit> MakeDirectory(Locator, OperationContext) override { return Error{ErrorCategory::Unsupported, "recycle-write-denied", Id()}; }
            bool SupportsParallelRemovals() const override { return inner_->SupportsParallelRemovals(); }
            bool SerializesDirectoryRemovals() const override { return inner_->SerializesDirectoryRemovals(); }
            std::size_t PreferredDeleteWorkers(Locator At) const override { return inner_->PreferredDeleteWorkers(std::move(At)); }
            bool SupportsTreeRemoval(const IStorageProvider& Reader, const Locator& At) const override { return inner_->SupportsTreeRemoval(Reader, At); }
            Result<std::unique_ptr<ITreeRemoval>> BeginTreeRemoval(EntrySnapshot Entry, TreeRemovalOptions Options, OperationContext Context) override
            { return inner_->BeginTreeRemoval(std::move(Entry), Options, Context); }
            std::size_t PreferredCopyWorkers(Locator From, Locator To) const override { return inner_->PreferredCopyWorkers(std::move(From), std::move(To)); }
            // 같은 볼륨의 병합은 파일마다 권한을 다시 상속해야 한다. 묶음 엔진은 다른 볼륨으로 옮길 때만 쓴다.
            bool SupportsTreeTransfer(const IStorageProvider& Reader, const Locator& From, const IWritableStorage& Target, const Locator& To) const override
            {
                if (!inner_->SupportsTreeTransfer(Reader, From, Target, To)) return false;
                const auto Same = inner_->CanRenameTo(From, To, {});
                return Same.HasValue() && !Same.Value();
            }
            std::size_t PreferredTreeTransferWorkers(Locator From, Locator To) const override { return inner_->PreferredTreeTransferWorkers(std::move(From), std::move(To)); }
            Result<std::unique_ptr<ITreeTransfer>> BeginTreeTransfer(EntrySnapshot Entry, Locator To, TreeTransferOptions Options, OperationContext Context) override
            { return inner_->BeginTreeTransfer(std::move(Entry), std::move(To), Options, Context); }
            Result<bool> CanRenameTo(Locator From, Locator To, OperationContext Context) override { return inner_->CanRenameTo(std::move(From), std::move(To), Context); }
            Result<std::optional<EntrySnapshot>> InspectRenameTarget(Locator At, OperationContext Context) override { return inner_->InspectRenameTarget(std::move(At), Context); }
            Result<Unit> Remove(EntrySnapshot Entry, OperationContext Context) override
            {
                const auto Path = pathOf(Entry);
                auto Done = inner_->Remove(std::move(Entry), Context);
                if (Done.HasValue()) cleanup_->Gone(Path);
                return Done;
            }
            Result<Unit> Rename(EntrySnapshot Entry, Locator To, OperationContext Context) override
            {
                const auto Path = pathOf(Entry);
                auto Done = inner_->Rename(std::move(Entry), To, Context);
                settle(Path, To, Done.HasValue(), Done.HasValue() ? ErrorCategory{} : Done.Failure().category_);
                return Done;
            }
            Result<RenameReplacement> ReplaceByRename(EntrySnapshot Entry, Locator To, DestinationExpectation Expected, OperationContext Context) override
            {
                const auto Path = pathOf(Entry);
                auto Done = inner_->ReplaceByRename(std::move(Entry), To, std::move(Expected), Context);
                settle(Path, To, Done.HasValue() && Done.Value().supported_, Done.HasValue() ? ErrorCategory{} : Done.Failure().category_);
                return Done;
            }
        private:
            void settle(const QString& From, const Locator& To, bool Moved, ErrorCategory Category)
            {
                if (!Moved) { if (Category == ErrorCategory::AccessDenied) cleanup_->Refused(From); return; }
                const auto Target = QDir::toNativeSeparators(QString::fromStdString(To.root_));
                // 휴지통에 들어가면서 바뀐 권한을 새 위치의 것으로 돌린다. 실패해도 복원 자체는 끝났다.
                if (const auto Code = InheritPermissions(Target)) qCWarning(lcRecycleJob) << "되돌린 항목의 권한을 상속하지 못함" << Target << Code;
                cleanup_->Gone(From);
            }
            std::shared_ptr<IWritableStorage> inner_;
            std::shared_ptr<Cleanup> cleanup_;
        };
    }

    std::shared_ptr<IStorageProvider> ViewProvider()
    {
        static const std::shared_ptr<IStorageProvider> Value = std::make_shared<ListProvider>(false);
        return Value;
    }
    std::shared_ptr<IStorageProvider> OtherUsersProvider()
    {
        static const std::shared_ptr<IStorageProvider> Value = std::make_shared<ListProvider>(true);
        return Value;
    }
    Result<std::shared_ptr<hc::permissions::DirectoryElevationSession>> OpenOthers(const QString& Volume, const OperationContext& Context,
        hc::permissions::FileElevationLauncher Launcher)
    {
        const auto Root = Volume + (Volume.endsWith(u'\\') ? "" : "\\") + QStringLiteral("$Recycle.Bin");
        auto Opened = hc::permissions::OpenElevatedDirectorySession(Root, Context, std::move(Launcher));
        if (!Opened.HasValue()) return Opened.Failure();
        std::lock_guard Lock(SessionLock);
        Sessions.insert(keyOf(Volume), Opened.Value());
        return std::move(Opened.Value());
    }
    bool IsViewProvider(const IStorageProvider* Value) { return Value && (Value == ViewProvider().get() || Value == OtherUsersProvider().get()); }

    ViewSummary LastSummary(const Locator& At, bool Others)
    {
        const auto Path = QString::fromStdString(At.root_);
        const auto Key = keyOf(IsShellBin(At) ? QString::fromLatin1(ShellLocation) : Locate(Path).RootPath()) + (Others ? "|others" : "");
        std::lock_guard Lock(SummaryLock);
        return Summaries.value(Key);
    }

    Result<Unit> Adapt(FileOperationRequest& Request, Transfer Kind)
    {
        if (std::ranges::none_of(Request.sources_, [](const OperationSource& Source) { return isRoot(Source.entry_); })) return Unit{};
        std::vector<OutputName> Names; Names.reserve(Request.sources_.size());
        for (const auto& Source : Request.sources_) {
            const auto Path = pathOf(Source.entry_);
            const auto Original = isRoot(Source.entry_) ? OriginalName(Path) : QString{};
            // 하나만 골라 새 이름을 정한 경우( destinationName_ )는 요청의 이름이 우선한다.
            Names.push_back({QString::fromStdString(Source.relativeParent_), Original.isEmpty() ? QString::fromStdString(Source.entry_.name_) : Original, Source.entry_.directory_});
        }
        if (Kind != Transfer::Purge) MakeUnique(Names);
        const auto Reader = std::make_shared<JobReader>();
        std::vector<JobItem> Items;
        for (std::size_t Index = 0; Index < Request.sources_.size(); ++Index) {
            auto& Source = Request.sources_[Index];
            if (Source.entry_.locator_.kind_ != LocatorKind::Local) return Error{ErrorCategory::InvalidRequest, "recycle-source-kind"};
            if (isRoot(Source.entry_)) Items.push_back({pathOf(Source.entry_), InfoPath(pathOf(Source.entry_))});
            auto Listed = Kind == Transfer::Purge ? Source.entry_ : EntrySnapshot{};
            auto Bound = Reader->Bind(std::move(Source.entry_), Names[Index].name_);
            if (Bound.HasValue()) { Source.entry_ = std::move(Bound.Value()); continue; }
            // 다른 사용자의 항목은 내 권한으로 조회할 수 없다. 관리자 권한 도우미가 지울 때 다시 확인한다.
            if (Kind != Transfer::Purge || Bound.Failure().category_ != ErrorCategory::AccessDenied) return Bound.Failure();
            Listed.name_ = Names[Index].name_.toStdString(); Source.entry_ = std::move(Listed);
        }
        const auto Clean = std::make_shared<Cleanup>(std::move(Items));
        const auto Output = std::make_shared<Writer>(Reader, Clean);
        const bool Reads = Request.operation_ == FileOperation::Copy;
        for (auto& Source : Request.sources_) { Source.reader_ = Reader; if (!Reads) Source.writer_ = Output; }
        if (Kind != Transfer::Purge) Request.offerKeepBoth_ = true;
        // 딸린 파일( 사이드카 )은 $R 이름으로 찾을 수 없다. 끝맺음이 있는 요청은 그 확인을 건너뛴다.
        if (Reads) Request.finished_ = [] {}; else Request.finished_ = [Clean] { Clean->Finish(); };
        return Unit{};
    }

    Result<RestorePlan> PlanRestore(const std::vector<EntrySnapshot>& Entries, ConflictPolicy Conflict)
    {
        RestorePlan Plan;
        QMap<QString, std::vector<OperationSource>> Volumes;
        QHash<QString, bool> Exists;
        for (const auto& Entry : Entries) {
            const auto Path = pathOf(Entry);
            const auto Info = isRoot(Entry) ? ReadInfo(InfoPath(Path)) : std::nullopt;
            // 셸이 적은 경로도 믿지 않는다. 드라이브 아래의 평범한 이름만 받는다( 나머지는 작업이 다시 검사한다 ).
            if (!Info || Info->originalPath_.size() < 4 || Info->originalPath_[1] != u':' || Info->originalPath_[2] != u'\\') { Plan.skipped_.push_back(Entry); continue; }
            const auto Folder = ParentFolder(Info->originalPath_);
            OperationSource Source; Source.entry_ = Entry;
            Source.relativeParent_ = Folder.mid(3).toStdString();
            auto Known = Exists.find(Folder.toCaseFolded());
            if (Known == Exists.end()) Known = Exists.insert(Folder.toCaseFolded(), GetFileAttributesW(native(Folder).c_str()) != INVALID_FILE_ATTRIBUTES);
            if (!*Known) { ++Plan.missingFolders_; if (!Plan.newFolders_.contains(Folder, Qt::CaseInsensitive)) Plan.newFolders_.append(Folder); }
            Volumes[Info->originalPath_.left(3).toUpper()].push_back(std::move(Source));
        }
        for (auto It = Volumes.begin(); It != Volumes.end(); ++It) {
            FileOperationRequest Request;
            Request.operation_ = FileOperation::Move;
            Request.sources_ = std::move(It.value());
            Request.destination_ = {LocatorKind::Local, It.key().toStdString()};
            Request.destinationWriter_ = MakeNativeWritableStorage(LocatorKind::Local, MakeNativeReadProvider(LocatorKind::Local));
            Request.conflict_ = Conflict; Request.createParents_ = true;
            Request.presentation_ = JobKind::RecycleRestore;
            // 되돌리기는 크기를 미리 셀 필요가 없다. 같은 볼륨에서는 이름만 바꾼다.
            Request.calculateSizeBefore_ = false;
            const auto Ready = Adapt(Request, Transfer::Restore);
            if (!Ready.HasValue()) return Ready.Failure();
            Plan.requests_.push_back(std::move(Request));
        }
        return Plan;
    }

    Result<FileOperationRequest> PlanPurge(std::vector<EntrySnapshot> Entries, const OperationContext& Context)
    {
        FileOperationRequest Request;
        Request.operation_ = FileOperation::Delete; Request.deleteMode_ = DeleteMode::Permanent;
        Request.confirmDelete_ = false; Request.readOnly_ = ReadOnlyPolicy::Allow;
        QStringList Folders; QSet<QString> Wanted;
        // 지운 폴더 안의 파일은 Adapt 가 건드리지 않는다. 일반 파일처럼 지운다.
        const auto Native = MakeNativeReadProvider(LocatorKind::Local); const auto Plain = MakeNativeWritableStorage(LocatorKind::Local, Native);
        const auto Add = [&](EntrySnapshot Entry) {
            OperationSource Source; Source.entry_ = std::move(Entry); Source.reader_ = Native; Source.writer_ = Plain;
            Request.sources_.push_back(std::move(Source));
        };
        for (auto& Entry : Entries) {
            const auto At = Locate(pathOf(Entry));
            if (At.kind_ == Place::Kind::Item && !At.Own()) {
                if (const auto Folder = ParentFolder(At.item_); !Folders.contains(Folder)) Folders.append(Folder);
                Wanted.insert(keyOf(At.item_));
            }
            if (At.kind_ == Place::Kind::Inside) {
                // 목록을 읽은 공급자가 아니라 이 작업의 공급자에 묶는다. 파일이 바뀌었는지는 실행할 때 확인한다.
                auto Bound = BindNativeSnapshot(*Native, std::move(Entry));
                if (!Bound.HasValue()) return Bound.Failure();
                Add(std::move(Bound.Value()));
                continue;
            }
            Add(std::move(Entry));
        }
        for (const auto& Folder : std::as_const(Folders)) {
            const auto Session = sessionFor(Locate(Folder).volume_);
            if (!Session) continue;                 // HC 자체가 관리자 권한이면 일반 삭제처럼 $I 를 바로 지울 수 있다
            const auto Reader = std::make_shared<ElevatedReader>(Session);
            auto Items = ReadFolder(*Reader, Folder, Context);
            if (!Items.HasValue()) return Items.Failure();
            for (auto& Item : Items.Value().items_)
                if (Item.infoEntry_ && Wanted.contains(keyOf(Item.contentPath_))) Add(std::move(*Item.infoEntry_));
        }
        const auto Ready = Adapt(Request, Transfer::Purge);
        if (!Ready.HasValue()) return Ready.Failure();
        return Request;
    }

    std::optional<BinTotals> CountOwn(const QStringList& Volumes)
    {
        OperationContext Context; Context.workerRead_ = true;
        const auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        std::optional<BinTotals> Totals;
        for (const auto& Volume : Volumes) {
            const auto Items = ReadFolder(*Reader, OwnFolder(Volume), Context);
            if (!Items.HasValue()) continue;
            if (!Totals) Totals.emplace();
            Totals->items_ += int(Items.Value().items_.size());
            for (const auto& Item : Items.Value().items_)
                Totals->bytes_ += Item.info_ ? Item.info_->size_ : Item.entry_.directory_ ? 0 : Item.entry_.size_;
        }
        return Totals;
    }

    Result<FileOperationRequest> PlanEmpty(const QStringList& Volumes, const OperationContext& Context)
    {
        FileOperationRequest Request;
        Request.operation_ = FileOperation::Delete; Request.deleteMode_ = DeleteMode::Permanent;
        // 확인은 이미 화면에서 받았다. 휴지통 안의 읽기 전용 파일을 다시 묻지 않는다.
        Request.confirmDelete_ = false; Request.readOnly_ = ReadOnlyPolicy::Allow;
        Request.presentation_ = JobKind::RecycleEmpty; Request.calculateSizeBefore_ = false;
        const auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        QStringList Orphans;
        std::optional<Error> First; bool Read = false;
        for (const auto& Volume : Volumes) {
            auto Items = ReadFolder(*Reader, OwnFolder(Volume), Context);
            if (!Items.HasValue()) { if (!First) First = Items.Failure(); continue; }
            Read = true; Orphans += Items.Value().orphanInfo_;
            for (auto& Item : Items.Value().items_) { OperationSource Source; Source.entry_ = std::move(Item.entry_); Request.sources_.push_back(std::move(Source)); }
        }
        if (!Read && First) return *First;
        if (Request.sources_.empty()) {
            for (const auto& Path : std::as_const(Orphans)) removeFile(Path);
            return Request;
        }
        const auto Ready = Adapt(Request, Transfer::Purge);
        if (!Ready.HasValue()) return Ready.Failure();
        Request.finished_ = [Finish = std::move(Request.finished_), Orphans] {
            // 휴지통 항목이 아닌 이름은 Adapt 가 건드리지 않는다. 짝을 잃은 기록만 여기서 지운다.
            for (const auto& Path : Orphans) if (auto Content = Path; IsInfoName(LeafName(Path))) {
                Content[Content.size() - LeafName(Content).size() + 1] = u'R';
                if (missing(Content)) removeFile(Path);
            }
            if (Finish) Finish();
        };
        return Request;
    }

    void NotifyShell(const QStringList& Folders)
    {
        for (const auto& Folder : Folders) SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, native(Folder).c_str(), nullptr);
        // 바탕 화면의 휴지통 아이콘( 비었음 / 있음 )을 다시 그리게 한다.
        PIDLIST_ABSOLUTE Bin = nullptr;
        if (FAILED(SHGetKnownFolderIDList(FOLDERID_RecycleBinFolder, KF_FLAG_DEFAULT, nullptr, &Bin))) return;
        SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_IDLIST | SHCNF_FLUSHNOWAIT, Bin, nullptr);
        CoTaskMemFree(Bin);
    }
}
