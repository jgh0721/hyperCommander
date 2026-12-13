// ZIPX assembly and volume conversion share one record writer. Keep payloads,
// AES authentication tags and data descriptors opaque during relocation.
namespace zipx {
using namespace zipMetadata;
constexpr unsigned MaxDisks = 9999;

Result<Unit> VerifyPayloads(Archive* Original, const QString& Path, const std::map<QString, const UpdateItem*>& Expected,
    OperationContext Context)
{
    QFile Before, After(Path);
    Directory Old;
    if (Original) {
        Before.setFileName(QString::fromStdString(Original->state_->archive_));
        if (!Before.open(QIODevice::ReadOnly)) return Bad();
        auto Source = Parse(Before, Context);
        if (!Source.HasValue()) return Source.Failure();
        Old = std::move(Source.Value());
    }
    if (!After.open(QIODevice::ReadOnly)) return Bad();
    auto Output = Parse(After, Context);
    if (!Output.HasValue()) return Output.Failure();
    static const std::map<QString, int> Ids{{"Copy", 0}, {"Deflate", 8}, {"Deflate64", 9}, {"BZip2", 12},
        {"LZMA", 14}, {"ZipZstd", 93}, {"XZ", 95}, {"PPMd", 98}};
    for (const auto& R : Output.Value().records_) {
        // Legacy code pages are resolved by the SDK during header verification.
        const auto Found = Expected.find(EntryKey(QString::fromUtf8(R.name_)));
        if (Found == Expected.end()) {
            if (Original && !(U16(R.central_, 8) & 0x800)) continue;
            return Bad();
        }
        const auto& Item = *Found->second;
        if (Item.old_ == UINT32_MAX) {
            const auto Actual = ZipMethod(R);
            // A ZIP encoder can retry incompressible members with Store.
            if (!Actual.HasValue() || (Actual.Value() != 0 && (!Ids.contains(Item.zipMethod_) || Actual.Value() != Ids.at(Item.zipMethod_))))
                return Failure("zipx-method-mismatch");
            continue;
        }
        if (Item.old_ >= Old.records_.size()) return Bad();
        const auto& From = Old.records_[Item.old_];
        if (From.packed_ != R.packed_) return Bad();
        for (uint64_t At = 0; At < R.packed_;) {
            if (auto Stop = Context.Check({"7zip"})) return *Stop;
            const auto Size = qsizetype(std::min<uint64_t>(R.packed_ - At, 1024 * 1024));
            const auto Bytes = Read(Before, From.data_ + At, Size);
            if (Bytes.size() != Size || Bytes != Read(After, R.data_ + At, Size)) return Failure("zipx-retained-data-changed");
            At += Size;
        }
    }
    return Unit{};
}

QString Part(const QString& Final, unsigned Index)
{
    return Final.left(Final.size() - 4) + QString("zx%1").arg(Index + 1, 2, 10, QChar('0'));
}

Result<QStringList> Members(const QString& Path)
{
    QStringList Paths;
    if (QFileInfo::exists(Path)) {
        QFile Input(Path);
        if (!Input.open(QIODevice::ReadOnly)) return Failure("zipx-volume-open");
        const auto Start = std::max<qint64>(0, Input.size() - 65557);
        const auto Tail = Read(Input, Start, Input.size() - Start);
        for (auto I = Tail.size() - 22; I >= 0; --I) {
            if (U32(Tail, I) != 0x06054b50 || I + 22 + U16(Tail, I + 20) != Tail.size()) continue;
            const unsigned Last = U16(Tail, I + 4);
            if (Last >= MaxDisks || U16(Tail, I + 6) > Last) return Bad();
            for (unsigned J = 0; J < Last; ++J) Paths.push_back(Part(Path, J));
            break;
        }
        Paths.push_back(Path);
    }
    return Paths;
}

Result<QStringList> Assemble(const QStringList& Sources, const QString& Target, uint64_t Capacity,
    uint64_t Limit, OperationContext Context, const std::vector<uint64_t>& Disks = {0})
{
    QFile File;
    QStringList Outputs;
    uint64_t Total = 0;
    const bool Split = Capacity && uint64_t(QFileInfo(Sources.front()).size()) > Capacity;
    if (!Split) Capacity = INT64_MAX;
    auto Space = [&] { return Capacity - uint64_t(File.pos()); };
    auto Reserve = [&](uint64_t Count) {
        if (Count > Capacity || Count > Limit - Total) return false;
        if (File.isOpen()) {
            if (Count <= Space()) return true;
            if (!File.flush()) return false;
            File.close();
        }
        if (Outputs.size() >= MaxDisks) return false;
        Outputs.push_back(Split ? Part(Target, unsigned(Outputs.size())) : Target);
        File.setFileName(Outputs.back());
        return File.open(QIODevice::NewOnly | QIODevice::WriteOnly);
    };
    auto Write = [&](QByteArrayView Bytes) {
        if (uint64_t(Bytes.size()) > Limit - Total || uint64_t(Bytes.size()) > Space()
            || File.write(Bytes.data(), Bytes.size()) != Bytes.size()) return false;
        Total += Bytes.size();
        return true;
    };
    if (!Reserve(4) || (Split && !Write(QByteArrayView("PK\x07\x08", 4)))) return Failure("zipx-volume-create");
    std::vector<Record> Records;
    QByteArray Comment;
    for (const auto& Source : Sources) {
        QFile Input(Source);
        if (!Input.open(QIODevice::ReadOnly)) return Failure("zipx-layout-input");
        auto Layout = Parse(Input, Context, Disks);
        if (!Layout.HasValue()) return Layout.Failure();
        Comment = Layout.Value().comment_;
        for (auto& R : Layout.Value().records_) {
            if (R.alignment_) return Failure("zipx-volume-alignment", ErrorCategory::Unsupported);
            if (!Reserve(R.data_ - R.offset_)) return Failure("zipx-volume-header");
            R.output_ = uint64_t(File.pos());
            Put16(R.central_, 34, uint16_t(Outputs.size() - 1));
            if (!Relocate(R).HasValue()) return Bad();
            for (auto At = R.offset_; At < R.end_;) {
                if (const auto Stop = Context.Check({"7zip"})) return *Stop;
                if (!Reserve(At == R.data_ + R.packed_ ? R.end_ - At : 1)) return Failure("zipx-volume-space");
                const auto Next = At < R.data_ + R.packed_ ? R.data_ + R.packed_ : R.end_;
                const auto N = qsizetype(std::min<uint64_t>({Next - At, Space(), 1024 * 1024}));
                const auto Bytes = Read(Input, At, N);
                if (Bytes.size() != N || !Write(Bytes)) return Failure("zipx-volume-transfer");
                At += N;
            }
            Records.push_back(std::move(R));
        }
    }
    const auto Start = Total;
    uint64_t Central = File.pos(), OnDisk = 0;
    uint16_t First = uint16_t(Outputs.size() - 1);
    for (const auto& R : Records) {
        if (const auto Stop = Context.Check({"7zip"})) return *Stop;
        const auto Bytes = R.central_ + R.name_ + R.extra_ + R.comment_;
        const auto Previous = Outputs.size();
        if (!Reserve(Bytes.size())) return Failure("zipx-volume-directory");
        if (Previous != Outputs.size()) OnDisk = 0;
        if (Start == Total) { Central = File.pos(); First = uint16_t(Outputs.size() - 1); }
        if (!Write(Bytes)) return Failure("zipx-volume-central");
        ++OnDisk;
    }
    const uint64_t Size = Total - Start, Count = Records.size();
    const bool Wide = Count >= UINT16_MAX || Size >= UINT32_MAX || Central >= UINT32_MAX;
    const auto Last = Outputs.size();
    if (!Reserve(22 + Comment.size() + (Wide ? 76 : 0))) return Failure("zipx-volume-tail");
    if (Last != Outputs.size()) OnDisk = 0;
    const auto Current = uint16_t(Outputs.size() - 1);
    if (Wide) {
        QByteArray End(56, 0), Locator(20, 0);
        Put32(End, 0, 0x06064b50); Put64(End, 4, 44); Put16(End, 12, 45); Put16(End, 14, 45);
        Put32(End, 16, Current); Put32(End, 20, First); Put64(End, 24, OnDisk); Put64(End, 32, Count);
        Put64(End, 40, Size); Put64(End, 48, Central);
        Put32(Locator, 0, 0x07064b50); Put32(Locator, 4, Current); Put64(Locator, 8, File.pos()); Put32(Locator, 16, Current + 1);
        if (!Write(End) || !Write(Locator)) return Failure("zipx-volume-zip64");
    }
    QByteArray End(22, 0);
    Put32(End, 0, 0x06054b50); Put16(End, 4, Current); Put16(End, 6, First);
    Put16(End, 8, uint16_t(std::min<uint64_t>(OnDisk, UINT16_MAX)));
    Put16(End, 10, uint16_t(std::min<uint64_t>(Count, UINT16_MAX)));
    Put32(End, 12, uint32_t(std::min<uint64_t>(Size, UINT32_MAX)));
    Put32(End, 16, uint32_t(std::min<uint64_t>(Central, UINT32_MAX)));
    Put16(End, 20, uint16_t(Comment.size()));
    if (!Write(End) || !Write(Comment) || !File.flush()) return Failure("zipx-volume-flush");
    File.close();
    if (Split) {
        if (!File.rename(Target)) return Failure("zipx-volume-final");
        Outputs.back() = Target;
    }
    return Outputs;
}

Result<uint64_t> Join(const QStringList& Paths, const QString& Output, uint64_t Limit, OperationContext Context)
{
    QFile Joined(Output + ".joined");
    if (!Joined.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return Failure("zipx-join-open");
    const auto Cleanup = qScopeGuard([&] { Joined.close(); Joined.remove(); });
    uint64_t Capacity = 0;
    std::vector<uint64_t> Disks;
    for (const auto& Path : Paths) {
        QFile Input(Path);
        if (!Input.open(QIODevice::ReadOnly) || Input.size() <= 0 || uint64_t(Input.size()) > Limit - Joined.pos())
            return Failure("zipx-volume-missing-or-limit");
        Disks.push_back(Joined.pos());
        Capacity = std::max<uint64_t>(Capacity, Input.size());
        if (!Joined.pos() && Input.peek(4) != QByteArray("PK\x07\x08", 4)) return Bad();
        while (!Input.atEnd()) {
            if (const auto Stop = Context.Check({"7zip"})) return *Stop;
            const auto Bytes = Input.read(1024 * 1024);
            if (Bytes.isEmpty() || Joined.write(Bytes) != Bytes.size()) return Failure("zipx-join-transfer");
        }
    }
    if (!Joined.flush()) return Failure("zipx-join-flush");
    Joined.close();
    auto Done = Assemble({Joined.fileName()}, Output, 0, Limit, Context, Disks);
    if (!Done.HasValue()) return Done.Failure();
    return Capacity;
}
}
