namespace {
namespace zipx {
using Pins = std::vector<std::shared_ptr<void>>;

struct PinnedVolume { std::shared_ptr<void> pin_; QByteArray token_; };

// The identity survives a rename in the same directory. Reject reparse points
// and use the same revision comparison as native storage before replacement.
Result<PinnedVolume> PinVolume(const QString& Path, const std::optional<ResourceRevision>& Expected = {})
{
    const auto Name = native::FilePath(Path);
    const auto File = CreateFileW(reinterpret_cast<LPCWSTR>(Name.utf16()), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (File == INVALID_HANDLE_VALUE) return Failure("zipx-volume-pin");
    std::shared_ptr<void> Pin(File, [](HANDLE Handle) { CloseHandle(Handle); });
    BY_HANDLE_FILE_INFORMATION Info{};
    if (!GetFileInformationByHandle(File, &Info) || (Info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))
        || (Expected && !native::MatchesRevision(*Expected, Info, File, Name.toStdWString())))
        return Failure("zipx-volume-changed", ErrorCategory::StaleRevision);
    return PinnedVolume{std::move(Pin), QByteArray::fromStdString(native::HandleRevision(Info).token_)};
}
// Reads the whole volume. An optional copy receives the same bytes.
Result<QByteArray> Identity(const QString& Path, OperationContext Context,
    std::optional<ResourceRevision> Expected = {}, Pins* Hold = nullptr, QFile* Copy = nullptr)
{
    auto Volume = PinVolume(Path, Expected);
    if (!Volume.HasValue()) return Volume.Failure();
    hc::crypto::Sha256 Hash;
    QByteArray Buffer(1024 * 1024, Qt::Uninitialized);
    for (;;) {
        if (auto Stop = Context.Check({"7zip"})) return *Stop;
        DWORD Done = 0;
        if (!ReadFile(Volume.Value().pin_.get(), Buffer.data(), DWORD(Buffer.size()), &Done, nullptr)) return Failure("zipx-volume-read");
        if (!Done) break;
        Hash.AddData(QByteArrayView(Buffer.constData(), Done));
        if (Copy && Copy->write(Buffer.constData(), Done) != Done) return Failure("zipx-volume-transfer");
    }
    if (Hold) Hold->push_back(std::move(Volume.Value().pin_));
    return Volume.Value().token_ + '/' + Hash.Result().toHex();
}
bool OnServer(const QString& Path) { return native::ServerLocation({LocatorKind::Local, Path.toStdString()}); }
// This operation has already read or written the volume, whose identity is known.
// On a server its ID, size and modification time are compared: reading the
// contents again would download the complete volume.
Result<QByteArray> KnownIdentity(const QString& Path, const QByteArray& Known, OperationContext Context,
    std::optional<ResourceRevision> Expected = {}, Pins* Hold = nullptr)
{
    if (!OnServer(Path)) return Identity(Path, std::move(Context), std::move(Expected), Hold);
    auto Volume = PinVolume(Path, Expected);
    if (!Volume.HasValue()) return Volume.Failure();
    if (Known.left(Known.lastIndexOf('/')) != Volume.Value().token_) return Volume.Value().token_;
    if (Hold) Hold->push_back(std::move(Volume.Value().pin_));
    return Known;
}
Result<Unit> Upload(const QString& From, const QString& To, const OperationContext& Context)
{
    const auto Progress = [](LARGE_INTEGER, LARGE_INTEGER, LARGE_INTEGER, LARGE_INTEGER, DWORD, DWORD, HANDLE, HANDLE, LPVOID Data) -> DWORD {
        return static_cast<const OperationContext*>(Data)->Check({"7zip"}) ? PROGRESS_CANCEL : PROGRESS_CONTINUE;
    };
    if (const auto Stop = Context.Check({"7zip"})) return *Stop;
    if (CopyFileExW(reinterpret_cast<LPCWSTR>(native::FilePath(From).utf16()), reinterpret_cast<LPCWSTR>(native::FilePath(To).utf16()),
        Progress, const_cast<OperationContext*>(&Context), nullptr, COPY_FILE_FAIL_IF_EXISTS)) return Unit{};
    if (const auto Stop = Context.Check({"7zip"})) return *Stop;
    return Failure("zipx-volume-upload");
}

QString Key(const QString& Path)
{
    const QFileInfo Info(Path);
    const auto Id = QCryptographicHash::hash(Info.fileName().toCaseFolded().toUtf8(), QCryptographicHash::Sha256).toHex();
    return Info.dir().filePath(".hc-zipx-" + QString::fromLatin1(Id.left(24)));
}
bool Move(const QString& From, const QString& To)
{
    return MoveFileExW(reinterpret_cast<LPCWSTR>(native::FilePath(From).utf16()),
        reinterpret_cast<LPCWSTR>(native::FilePath(To).utf16()), MOVEFILE_WRITE_THROUGH);
}

QStringList Names(const QString& Final, qsizetype Count)
{
    QStringList Out;
    if (Count > 0) {
        for (qsizetype I = 1; I < Count; ++I) Out.push_back(Part(Final, unsigned(I - 1)));
        Out.push_back(Final);
    }
    return Out;
}

// Own: this process has just finished the publication, so its volumes are known.
Result<Unit> Recover(const QString& Final, bool Own = false)
{
    const auto Prefix = Key(Final);
    QFile Journal(Prefix + ".journal");
    if (!Journal.exists()) return Unit{};
    const auto Pending = [&] {
        auto Error = Failure("zipx-recovery-required");
        Error.userAction_ = Journal.fileName().toStdString();
        return Error;
    };
    if (!Journal.open(QIODevice::ReadOnly) || Journal.size() > 8 * 1024 * 1024) return Pending();
    const auto Record = QJsonDocument::fromJson(hc::system::RevealUserData(Journal.readAll())).object();
    Journal.close();
    const auto Old = Record["old"].toArray(), New = Record["new"].toArray();
    if (Record["target"] != QFileInfo(Final).fileName().toCaseFolded() || Old.size() > MaxDisks
        || New.isEmpty() || New.size() > MaxDisks || !Record["committed"].isBool()) return Pending();
    const auto Previous = Names(Final, Old.size()), Current = Names(Final, New.size());
    const auto Matches = [Own](const QString& Path, const QJsonValue& Token) {
        const auto Known = Token.toString().toLatin1();
        auto Value = Own ? KnownIdentity(Path, Known, {}) : Identity(Path, {});
        return Value.HasValue() && Value.Value() == Known;
    };
    const bool Committed = Record["committed"].toBool();
    if (Committed) {
        for (qsizetype I = 0; I < Current.size(); ++I)
            if (!Matches(Current[I], New[I])) return Pending();
    } else {
        // Only roll back files with the exact staged identity. An unrelated
        // collision, even under the same stem, is never removed.
        for (auto I = Current.size(); I-- > 0;) {
            if (!QFileInfo::exists(Current[I])) continue;
            const auto J = Previous.indexOf(Current[I]);
            if (J >= 0 && Matches(Current[I], Old[J])) continue;
            if (!Matches(Current[I], New[I]) || !QFile::remove(Current[I])) return Pending();
        }
    }
    for (qsizetype I = 0; I < Previous.size(); ++I) {
        const auto Backup = Prefix + ".old" + QString::number(I);
        if (QFileInfo::exists(Backup)) {
            if (!Matches(Backup, Old[I])) return Pending();
            if (Committed ? !QFile::remove(Backup) : !Move(Backup, Previous[I])) return Pending();
        } else if (!Committed && !Matches(Previous[I], Old[I])) return Pending();
    }
    if (!Journal.remove()) return Pending();
    return Unit{};
}

class Publication final : public IWriteSession {
public:
    Locator destination_;
    QString final_;
    DestinationExpectation expected_;
    ZipxSnapshot old_, next_;
    std::unique_ptr<native::TemporaryDirectory> stage_;
    Result<Unit> SetMetadata(FileMetadata, OperationContext) override { return Failure("zipx-volume-metadata", ErrorCategory::Unsupported); }
    Result<Unit> Append(std::span<const std::byte>, OperationContext) override { return Failure("zipx-volume-immutable"); }
    Result<Unit> Abort() override { stage_.reset(); return Unit{}; }
    Result<WriteReceipt> Commit(OperationContext Context) override
    {
        if (!stage_) return Failure("zipx-session-closed");
        const auto Prefix = Key(final_);
        QLockFile Lock(Prefix + ".lock");
        if (!Lock.tryLock()) return Failure("zipx-volume-busy");
        if (QFileInfo::exists(Prefix + ".journal")) return Failure("zipx-recovery-required");
        QJsonArray Old, New;
        for (qsizetype I = 0; I < old_.names_.size(); ++I) {
            auto Id = KnownIdentity(old_.names_[I], old_.identities_[I], Context, I == old_.names_.size() - 1 ? expected_.revision_ : std::nullopt);
            if (!Id.HasValue() || Id.Value() != old_.identities_[I]
                || QFileInfo::exists(Prefix + ".old" + QString::number(I)))
                return Failure("zipx-volume-changed", ErrorCategory::StaleRevision);
            Old.append(QString::fromLatin1(Id.Value()));
        }
        const auto Targets = Names(final_, next_.names_.size());
        for (qsizetype I = 0; I < Targets.size(); ++I) {
            if (!old_.names_.contains(Targets[I]) && QFileInfo::exists(Targets[I]))
                return Failure("zipx-volume-collision", ErrorCategory::StaleRevision);
            New.append(QString::fromLatin1(next_.identities_[I]));
        }
        // A directory may be writable by other users. Authenticate the journal
        // before interpreting it as permission to undo a previous publication.
        const auto Persist = [&](bool Done) {
            QSaveFile File(Prefix + ".journal");
            const auto Data = hc::system::ProtectUserData(QJsonDocument(QJsonObject{{"target", QFileInfo(final_).fileName().toCaseFolded()},
                {"old", Old}, {"new", New}, {"committed", Done}}).toJson(QJsonDocument::Compact));
            if (Data.isEmpty()) return false;
            return File.open(QIODevice::WriteOnly) && File.write(Data) == Data.size() && File.commit();
        };
        if (auto Stop = Context.Check({"7zip"})) return *Stop;
        if (!Persist(false)) return Failure("zipx-journal-create");
        auto Leases = std::make_shared<Pins>();
        const auto Rollback = [&]() -> Result<WriteReceipt> {
            Leases->clear();
            auto Result = Recover(final_);
            if (!Result.HasValue()) return Result.Failure();
            return Failure("zipx-publish-rolled-back");
        };
        for (auto I = old_.names_.size(); I-- > 0;) {
            const auto Backup = Prefix + ".old" + QString::number(I);
            if (!Move(old_.names_[I], Backup)) return Rollback();
            auto Id = KnownIdentity(Backup, old_.identities_[I], {});
            if (!Id.HasValue() || Id.Value() != old_.identities_[I]) return Rollback();
        }
        for (qsizetype I = 0; I < Targets.size(); ++I) {
            if (!Move(next_.names_[I], Targets[I])) return Rollback();
            auto Id = KnownIdentity(Targets[I], next_.identities_[I], {}, {}, Leases.get());
            if (!Id.HasValue() || Id.Value() != next_.identities_[I]) return Rollback();
        }
        if (!Persist(true)) return Rollback();
        WriteReceipt Receipt;
        Receipt.destination_ = destination_;
        if (Context.pinPublishedFile_) Receipt.destinationLease_ = Leases;
        auto Clean = Recover(final_, true);
        if (!Clean.HasValue()) Receipt.cleanupErrors_.push_back(Clean.Failure());
        stage_.reset();
        return Receipt;
    }
};
}
}
std::unique_ptr<native::TemporaryDirectory> MakeZipxWorkFolder(const QString& Target, const QString& Prefix, uint64_t Bytes)
{
    const auto Local = QDir::tempPath();
    const auto Root = QDir::toNativeSeparators(Local.left(3));
    const bool Allowed = !qEnvironmentVariableIsSet("HC_ARCHIVE_LOCAL_STAGE") || qEnvironmentVariableIntValue("HC_ARCHIVE_LOCAL_STAGE") == 1;
    if (Allowed && zipx::OnServer(Target) && Root.size() == 3 && Root[1] == ':'
        && GetDriveTypeW(reinterpret_cast<LPCWSTR>(Root.utf16())) == DRIVE_FIXED) {
        const auto Free = QStorageInfo(Local).bytesAvailable() - 64 * 1024 * 1024;
        auto Folder = Free > 0 && Bytes < uint64_t(Free) ? std::make_unique<native::TemporaryDirectory>(Local, Prefix) : nullptr;
        if (Folder && Folder->IsValid()) return Folder;
    }
    return std::make_unique<native::TemporaryDirectory>(QFileInfo(Target).absolutePath(), Prefix);
}
uint64_t ZipxSetBytes(const QString& Path)
{
    uint64_t Total = 0;
    if (auto Set = zipx::Members(Path); Set.HasValue()) for (const auto& Name : Set.Value()) Total += uint64_t(QFileInfo(Name).size());
    return Total;
}
Result<ZipxSnapshot> StageZipxSet(const QString& Path, const QString& Single, uint64_t Limit, OperationContext Context)
{
    ZipxSnapshot Snapshot;
    if (!IsZipx(Path)) return Snapshot;
    QLockFile Lock(zipx::Key(Path) + ".lock");
    if (!Lock.tryLock()) return Failure("zipx-volume-busy");
    auto Recovered = zipx::Recover(Path);
    if (!Recovered.HasValue()) return Recovered.Failure();
    auto Set = zipx::Members(Path);
    if (!Set.HasValue()) return Set.Failure();
    Snapshot.names_ = Set.Value();
    if (Snapshot.names_.size() < 2) return Snapshot;
    zipx::Pins Hold;
    // Download the volumes of a server once, then join the local copies.
    const bool Download = zipx::OnServer(Path) && !zipx::OnServer(Single);
    QStringList Sources;
    const auto Cleanup = qScopeGuard([&] { if (Download) for (const auto& Name : Sources) QFile::remove(Name); });
    uint64_t Total = 0;
    for (const auto& Name : Snapshot.names_) {
        QFile Copy;
        if (Download) {
            if ((Total += uint64_t(QFileInfo(Name).size())) > Limit) return Failure("zipx-volume-missing-or-limit");
            Copy.setFileName(Single + ".part" + QString::number(Sources.size()));
            if (!Copy.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return Failure("zipx-volume-stage");
            Sources.push_back(Copy.fileName());
        }
        auto Id = zipx::Identity(Name, Context, {}, &Hold, Download ? &Copy : nullptr);
        if (!Id.HasValue()) return Id.Failure();
        if (Download && !Copy.flush()) return Failure("zipx-volume-stage");
        Snapshot.identities_.push_back(Id.Value());
    }
    auto Capacity = zipx::Join(Download ? Sources : Snapshot.names_, Single, Limit, Context);
    if (!Capacity.HasValue()) return Capacity.Failure();
    Snapshot.capacity_ = Capacity.Value();
    return Snapshot;
}

Result<std::unique_ptr<IWriteSession>> PrepareZipxSet(const QString& Single, Locator Target,
    DestinationExpectation Expected, uint64_t Capacity, OperationContext Context, ZipxSnapshot Previous)
{
    const auto Path = QString::fromStdString(Target.root_);
    if (!IsZipx(Path) || !QFileInfo(Path).isAbsolute() || (Target.kind_ != LocatorKind::Local && Target.kind_ != LocatorKind::Smb))
        return Failure("zipx-volume-target", ErrorCategory::InvalidRequest);
    auto Output = std::make_unique<zipx::Publication>();
    Output->destination_ = Target;
    Output->expected_ = Expected;
    Output->final_ = Path;
    Output->stage_ = std::make_unique<native::TemporaryDirectory>(QFileInfo(Path).absolutePath(), ".hc-volume-");
    if (!Output->stage_->IsValid()) return Failure("zipx-volume-stage");
    // Volumes for a server are divided and compared on a local disk. Only the
    // verified files are uploaded, once. The largest step holds the volumes and
    // two joined copies; the volumes of a replaced set need the same.
    const auto Work = !zipx::OnServer(Path) ? nullptr : MakeZipxWorkFolder(Path, ".hc-volume-",
        3 * uint64_t(QFileInfo(Single).size()) + (Previous.names_.isEmpty() ? 3 * ZipxSetBytes(Path) : 0));
    const bool Local = Work && Work->IsValid() && !zipx::OnServer(Work->Path());
    const auto& Stage = Local ? *Work : *Output->stage_;
    if (Previous.names_.isEmpty()) {
        auto Existing = StageZipxSet(Path, Stage.FilePath("old.zipx"), INT64_MAX, Context);
        if (!Existing.HasValue()) return Existing.Failure();
        Previous = std::move(Existing.Value());
    }
    if (Expected.exists_ != !Previous.names_.isEmpty() || (Expected.exists_ && !Expected.revision_ && !Previous.capacity_))
        return Failure("zipx-volume-changed", ErrorCategory::StaleRevision);
    if (Previous.names_.size() == 1) {
        auto Id = zipx::Identity(Path, Context, Expected.revision_);
        if (!Id.HasValue()) return Id.Failure();
        Previous.identities_ = {Id.Value()};
    }
    if (Previous.names_ != zipx::Names(Path, Previous.names_.size()) || Previous.identities_.size() != Previous.names_.size())
        return Failure("zipx-volume-membership");
    Output->old_ = std::move(Previous);
    auto Parts = zipx::Assemble({Single}, Stage.FilePath("new.zipx"), Capacity, INT64_MAX, Context);
    if (!Parts.HasValue()) return Parts.Failure();
    // Reserve only the names actually needed. Commit repeats this test after
    // the input recheck and uses non-replacing renames to close the race.
    for (const auto& Name : zipx::Names(Path, Parts.Value().size())) {
        if (Output->old_.names_.contains(Name) || !QFileInfo::exists(Name)) continue;
        auto Error = Failure("zipx-volume-collision", ErrorCategory::StaleRevision);
        Error.nativePath_ = Name.toStdString();
        return Error;
    }
    Output->next_.names_ = Parts.Value();
    zipx::Pins Hold;
    for (const auto& Name : Parts.Value()) {
        auto Id = zipx::Identity(Name, Context, {}, &Hold);
        if (!Id.HasValue()) return Id.Failure();
        Output->next_.identities_.push_back(Id.Value());
    }
    // Reverse the mapping and compare with the verified single-volume input.
    const auto Check = Parts.Value().size() == 1 ? Parts.Value().front() : Stage.FilePath("check.zipx");
    if (Parts.Value().size() > 1) {
        auto Joined = zipx::Join(Parts.Value(), Check, INT64_MAX, Context);
        if (!Joined.HasValue()) return Joined.Failure();
    }
    auto Original = zipx::Identity(Single, Context), Restored = zipx::Identity(Check, Context);
    if (!Original.HasValue() || !Restored.HasValue() || Original.Value().right(64) != Restored.Value().right(64))
        return Failure("zipx-volume-validation");
    if (Local) for (qsizetype I = 0; I < Output->next_.names_.size(); ++I) {
        auto& Name = Output->next_.names_[I]; auto& Id = Output->next_.identities_[I];
        const auto Remote = Output->stage_->FilePath(QFileInfo(Name).fileName());
        auto Sent = zipx::Upload(Name, Remote, Context);
        if (!Sent.HasValue()) return Sent.Failure();
        auto Volume = zipx::PinVolume(Remote);
        if (!Volume.HasValue()) return Volume.Failure();
        if (QFileInfo(Remote).size() != QFileInfo(Name).size()) return Failure("zipx-volume-upload");
        // The contents are those of the verified local volume.
        Id = Volume.Value().token_ + Id.mid(Id.lastIndexOf('/')); Name = Remote;
    }
    return std::unique_ptr<IWriteSession>(std::move(Output));
}
