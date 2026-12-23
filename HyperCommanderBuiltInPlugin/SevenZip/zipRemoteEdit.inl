namespace {
namespace zipMetadata {
// Random reads of an open remote file through one window, so that a directory
// with many entries needs few requests.
class RemoteSource {
public:
    RemoteSource(IReadStream& Stream, uint64_t Size, uint64_t Ahead, OperationContext Context)
        : stream_(Stream), size_(Size), ahead_(Ahead), context_(std::move(Context)) {}
    QByteArray Read(uint64_t At, qsizetype Size) {
        if (error_ || Size < 0 || At > size_ || uint64_t(Size) > size_ - At) return {};
        if (At < start_ || At + uint64_t(Size) > start_ + uint64_t(window_.size())) {
            const auto Wanted = qsizetype(std::min(std::max(uint64_t(Size), ahead_), size_ - At));
            window_.clear(); start_ = At;
            const auto Moved = stream_.Seek(At, context_).get();
            if (!Moved.HasValue()) { error_ = Moved.Failure(); return {}; }
            while (window_.size() < Wanted) {
                const auto Chunk = stream_.Read(size_t(Wanted - window_.size()), context_).get();
                if (!Chunk.HasValue()) { error_ = Chunk.Failure(); return {}; }
                if (Chunk.Value().bytes_.empty()) { error_ = Failure("zip-source-truncated", ErrorCategory::StaleRevision); return {}; }
                window_.append(reinterpret_cast<const char*>(Chunk.Value().bytes_.data()), qsizetype(Chunk.Value().bytes_.size()));
            }
        }
        return window_.mid(qsizetype(At - start_), Size);
    }
    qint64 size() const { return qint64(size_); }
    std::optional<Error> error_;
private:
    IReadStream& stream_;
    uint64_t size_, ahead_, start_ = 0;
    QByteArray window_;
    OperationContext context_;
};
QByteArray Read(RemoteSource& File, uint64_t At, qsizetype Size) { return File.Read(At, Size); }

class RemoteEdit final : public IRemoteZipEdit {
public:
    std::shared_ptr<IReadStream> stream_;
    std::shared_ptr<const ServerCopyKey> key_;
    uint64_t size_ = 0;
    Directory directory_;
    std::vector<RemoteZipMember> members_;
    std::map<uint64_t, size_t> order_; // physical position -> ordinal

    // The listing must describe exactly this directory, and nothing in it may
    // depend on a position, a signature or an encoding which this edit changes.
    bool Supported() {
        using Change = RemoteZipMember::Change;
        if (members_.empty() || directory_.records_.size() != members_.size()) return false;
        uint64_t Requests = 0, Previous = 0;
        for (size_t I = 0; I < members_.size(); ++I) order_.emplace(directory_.records_[I].offset_, I);
        // A program or marker before the first member, or members sharing data.
        if (order_.begin()->first || order_.size() != members_.size()) return false;
        for (const auto& [Offset, I] : order_) {
            const auto& R = directory_.records_[I]; const auto& Item = members_[I];
            const auto Flags = U16(R.central_, 8);
            if (Flags & 0x41) return false; // encrypted
            bool AlternateName = false; uint64_t Size = U32(R.central_, 24);
            const auto Extras = Fields(R.extra_); if (!Extras.HasValue()) return false;
            for (const auto& F : Extras.Value()) {
                if ((F.id_ >= 0x0014 && F.id_ <= 0x0019) || F.id_ == 0x9901 || alignment(F)) return false;
                if (F.id_ == 0x7075) AlternateName = true;
                if (F.id_ == 1 && Size == UINT32_MAX && F.data_.size() >= 8) Size = U64(F.data_, 0);
            }
            const auto Upper = R.name_.toUpper();
            if (Upper.startsWith("META-INF/") && (Upper.endsWith(".SF") || Upper.endsWith(".RSA") || Upper.endsWith(".DSA") || Upper.endsWith(".EC"))) return false;
            if ((!Item.directory_ && Size != Item.size_) || (Item.crc_ && Item.crc_ != U32(R.central_, 16))) return false;
            if (!AlternateName && (Flags & 0x800 || ascii(R.name_)) && EntryKey(QString::fromUtf8(R.name_)).toStdString() != Item.name_) return false;
            // A larger gap than a local extra field and a data descriptor holds
            // data of members which left the directory. The ordinary path drops it.
            if (R.end_ - R.data_ - R.packed_ > UINT16_MAX + 24) return false;
            if (Item.change_ == Change::Rename) {
                // One flag describes the encoding of both name and comment.
                if (!ascii(R.comment_) && bool(Flags & 0x800) == ascii(QByteArray::fromStdString(Item.target_))) return false;
                Requests += 3;
            } else if (Item.change_ == Change::Keep && (!Requests || Previous != Offset)) Requests += 2;
            if (Item.change_ != Change::Remove) Previous = R.end_;
            Requests += Item.origin_;
        }
        // Many separate requests cost more than transferring a small archive.
        return Requests <= size_ / (64 * 1024);
    }
    Result<Unit> WriteOrigins(const QString& Path, OperationContext Context) override {
        RemoteSource Source(*stream_, size_, 1024, Context);
        QFile File(Path); if (!File.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return Failure("zip-origin-stage");
        QByteArray Central; uint64_t Count = 0;
        for (size_t I = 0; I < members_.size(); ++I) if (members_[I].origin_) {
            auto R = directory_.records_[I]; // The original record may be read again.
            auto Local = ReadLocal(Source, R, directory_.central_); if (!Local.HasValue()) return Source.error_ ? *Source.error_ : Local.Failure();
            // An empty stored member with the same name, times and attributes.
            const auto Flags = uint16_t(U16(R.central_, 8) & 0x800);
            Put16(R.central_, 8, Flags); Put16(R.central_, 10, 0); Put16(R.local_, 6, Flags); Put16(R.local_, 8, 0);
            Put32(R.central_, 16, 0); Put32(R.central_, 20, 0); Put32(R.central_, 24, 0); Put32(R.central_, 42, 0);
            Put32(R.local_, 14, 0); Put32(R.local_, 18, 0); Put32(R.local_, 22, 0);
            for (auto* Extra : {&R.extra_, &R.localExtra_}) {
                auto List = Fields(*Extra); if (!List.HasValue()) return Bad();
                std::erase_if(List.Value(), [](const Field& F) { return F.id_ == 1; }); *Extra = Encode(List.Value());
            }
            Put16(R.local_, 28, uint16_t(R.localExtra_.size())); R.output_ = uint64_t(File.pos());
            if (!Relocate(R).HasValue()) return Bad();
            const auto Header = R.local_ + R.name_ + R.localExtra_;
            if (File.write(Header) != Header.size()) return Failure("zip-origin-write");
            Central += R.central_ + R.name_ + R.extra_ + R.comment_; ++Count;
        }
        const auto At = uint64_t(File.pos()); Central += EndRecords(Count, At, uint64_t(Central.size()), {});
        if (File.write(Central) != Central.size() || !File.flush()) return Failure("zip-origin-write");
        return Unit{};
    }
    Result<std::unique_ptr<IWriteSession>> Assemble(const QString& Added, IWritableStorage& Writer, Locator Target,
        DestinationExpectation Expected, uint64_t Limit, OperationContext Context) override {
        using Change = RemoteZipMember::Change;
        enum class From { Memory, Server, Added };
        struct Piece { From from_; uint64_t offset_ = 0, size_ = 0; QByteArray bytes_; };
        std::vector<Piece> Pieces; std::vector<WrittenBytes> Checks; uint64_t At = 0;
        const auto Memory = [&](QByteArray Bytes) {
            Checks.push_back({At, {reinterpret_cast<const std::byte*>(Bytes.constData()), reinterpret_cast<const std::byte*>(Bytes.constData()) + Bytes.size()}});
            At += uint64_t(Bytes.size()); Pieces.push_back({From::Memory, 0, uint64_t(Bytes.size()), std::move(Bytes)});
        };
        const auto Follows = [&](uint64_t Offset) { return !Pieces.empty() && Pieces.back().from_ == From::Server && Pieces.back().offset_ + Pieces.back().size_ == Offset; };
        const auto Copy = [&](uint64_t Offset, uint64_t End) {
            if (Follows(Offset)) Pieces.back().size_ += End - Offset; else if (End > Offset) Pieces.push_back({From::Server, Offset, End - Offset});
            At += End - Offset;
        };
        RemoteSource Source(*stream_, size_, 1024, Context);
        for (const auto& [Offset, I] : order_) {
            if (const auto Stop = Context.Check({"7zip"})) return *Stop;
            auto& R = directory_.records_[I]; const auto& Item = members_[I];
            if (Item.change_ == Change::Remove) continue;
            R.output_ = At;
            if (Item.change_ == Change::Rename || !Follows(Offset)) {
                auto Local = ReadLocal(Source, R, directory_.central_); if (!Local.HasValue()) return Source.error_ ? *Source.error_ : Local.Failure();
                const auto Extras = Fields(R.localExtra_); if (!Extras.HasValue()) return Bad();
                if (std::ranges::any_of(Extras.Value(), alignment)) return Bad();
            }
            if (Item.change_ == Change::Rename) {
                auto Done = rename(R, QString::fromStdString(Item.target_) + (Item.directory_ ? "/" : "")); if (!Done.HasValue()) return Done.Failure();
                Memory(R.local_ + R.name_ + R.localExtra_); Copy(R.data_, R.end_);
                continue;
            }
            if (!Follows(Offset)) {
                const auto Header = R.local_ + R.name_ + R.localExtra_; const auto* First = reinterpret_cast<const std::byte*>(Header.constData());
                Checks.push_back({At, {First, First + Header.size()}});
            }
            Copy(R.offset_, R.end_);
        }
        QFile File(Added); Directory New;
        if (!Added.isEmpty()) {
            if (!File.open(QIODevice::ReadOnly)) return Failure("zip-added-open");
            auto Parsed = Parse(File, Context); if (!Parsed.HasValue()) return Parsed.Failure(); New = std::move(Parsed.Value());
            for (auto& R : New.records_) R.output_ = At + R.offset_;
            Pieces.push_back({From::Added, 0, New.central_}); At += New.central_;
        }
        const auto Central = At; QByteArray Tail; uint64_t Count = 0;
        const auto Record = [&](zipMetadata::Record& R) { ++Count; if (!Relocate(R).HasValue()) return false; Tail += R.central_ + R.name_ + R.extra_ + R.comment_; return true; };
        for (size_t I = 0; I < members_.size(); ++I) if (members_[I].change_ != Change::Remove && !Record(directory_.records_[I])) return Bad();
        for (auto& R : New.records_) if (!Record(R)) return Bad();
        const auto Size = uint64_t(Tail.size()); Memory(Tail + EndRecords(Count, Central, Size, directory_.comment_));
        if (At > Limit) return Failure("archive-output-budget", ErrorCategory::BudgetExceeded);

        auto WriteContext = Context; WriteContext.expectedWriteBytes_ = At; WriteContext.serverCopyKey_ = key_;
        auto Session = Writer.BeginWrite(std::move(Target), std::move(Expected), WriteContext); if (!Session.HasValue()) return Session;
        const auto Refused = [&]() -> Result<std::unique_ptr<IWriteSession>> {
            const auto Cleaned = Session.Value()->Abort(); if (!Cleaned.HasValue()) return Cleaned.Failure();
            return std::unique_ptr<IWriteSession>{};
        };
        const auto Unit = qsizetype(std::min<size_t>(Context.maxReadBytes_, 1024 * 1024)); uint64_t Total = 0;
        for (const auto& Piece : Pieces) for (uint64_t Done = 0; Done < Piece.size_;) {
            if (const auto Stop = Context.CheckOrWait({"7zip"})) return *Stop;
            uint64_t Bytes = 0;
            if (Piece.from_ == From::Server) {
                auto Step = Session.Value()->AppendFromServer(*key_, Piece.offset_ + Done, Piece.size_ - Done, Context); if (!Step.HasValue()) return Step.Failure();
                if (!Step.Value().supported_ || !Step.Value().bytes_) return Refused();
                Bytes = Step.Value().bytes_;
            } else {
                const auto Next = qsizetype(std::min(uint64_t(Unit), Piece.size_ - Done));
                const auto Data = Piece.from_ == From::Memory ? Piece.bytes_.mid(qsizetype(Done), Next) : zipMetadata::Read(File, Done, Next);
                if (Data.size() != Next) return Failure("zip-added-read");
                auto Written = Session.Value()->Append({reinterpret_cast<const std::byte*>(Data.constData()), size_t(Next)}, Context); if (!Written.HasValue()) return Written.Failure();
                Bytes = uint64_t(Next);
            }
            Done += Bytes; Total += Bytes;
            if (Context.reportProgress_) { OperationContext::Progress Progress; Progress.bytesDone_ = Total; Progress.bytesTotal_ = At; Context.reportProgress_(Progress); }
        }
        const auto Matches = Session.Value()->CheckWritten(Checks, Context); if (!Matches.HasValue()) return Matches.Failure();
        if (!Matches.Value()) return Refused();
        return Session;
    }
private:
    static bool alignment(const Field& F) { return F.id_ == 0xa11e || F.id_ == 0xd935; }
    static bool ascii(const QByteArray& Text) { return std::ranges::none_of(Text, [](char Byte) { return quint8(Byte) > 127; }); }
    static Result<Unit> rename(Record& R, const QString& Name) {
        const auto Bytes = Name.toUtf8(); if (Bytes.size() > UINT16_MAX) return Bad();
        for (auto* Extra : {&R.extra_, &R.localExtra_}) {
            // Refuses fields which are bound to the old name or its contents.
            auto Allowed = Persistent(*Extra); if (!Allowed.HasValue()) return Allowed.Failure();
            auto List = Fields(*Extra); if (!List.HasValue()) return Bad();
            std::erase_if(List.Value(), [](const Field& F) { return F.id_ == 0x7075; });
            for (auto& F : List.Value()) if (F.id_ == 0x554e) { auto Alternate = XceedName(F.data_, Name); if (!Alternate.HasValue()) return Alternate.Failure(); F.data_ = std::move(Alternate.Value()); }
            *Extra = Encode(List.Value()); if (Extra->size() > UINT16_MAX) return Bad();
        }
        const auto Flags = uint16_t((U16(R.central_, 8) & ~0x800) | (ascii(Bytes) ? 0 : 0x800)); R.name_ = Bytes;
        Put16(R.central_, 8, Flags); Put16(R.central_, 28, uint16_t(Bytes.size())); Put16(R.central_, 30, uint16_t(R.extra_.size()));
        Put16(R.local_, 6, Flags); Put16(R.local_, 26, uint16_t(Bytes.size())); Put16(R.local_, 28, uint16_t(R.localExtra_.size()));
        return Unit{};
    }
};
} // namespace zipMetadata
}
Result<std::unique_ptr<IRemoteZipEdit>> OpenRemoteZip(std::shared_ptr<IReadStream> Source, uint64_t Size,
    std::shared_ptr<const ServerCopyKey> Key, std::vector<RemoteZipMember> Members, OperationContext Context)
{
    if (!Source || !Key || Size > uint64_t(INT64_MAX)) return Failure("zip-remote-source", ErrorCategory::InvalidRequest);
    auto Edit = std::make_unique<zipMetadata::RemoteEdit>();
    {
        zipMetadata::RemoteSource File(*Source, Size, 1024 * 1024, Context);
        auto Parsed = zipMetadata::Parse(File, Context, {0}, false);
        if (File.error_) return *File.error_;
        if (const auto Stop = Context.Check({"7zip"})) return *Stop;
        if (!Parsed.HasValue()) return std::unique_ptr<IRemoteZipEdit>{};
        Edit->directory_ = std::move(Parsed.Value());
    }
    Edit->stream_ = std::move(Source); Edit->key_ = std::move(Key); Edit->size_ = Size; Edit->members_ = std::move(Members);
    if (!Edit->Supported()) return std::unique_ptr<IRemoteZipEdit>{};
    return std::unique_ptr<IRemoteZipEdit>(std::move(Edit));
}
