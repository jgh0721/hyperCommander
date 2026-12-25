#include "wcxHostService.hpp"
#include "UniqueLibs/wcxBackend.hpp"
#include "../commonLibs/Qt/sha256.hpp"
#include <QJsonArray>
#include <QJsonDocument>

namespace hc::plugins
{
    using namespace storage;
    namespace { Error Invalid(const char* Code = "host-archive-payload") { return {ErrorCategory::InvalidRequest, Code, {"wcx"}}; } }
    Result<ReadChunk> WcxHostService::ReadStream(const QJsonObject& Request, OperationContext Context)
    {
        auto Id=WireUnsigned(Request["archiveStream"]),Ordinal=WireUnsigned(Request["ordinal"]),Count=WireUnsigned(Request["count"]);
        if (Request.size()!=3 || !Id.HasValue() || !Ordinal.HasValue() || Ordinal.Value()>UINT32_MAX || !Count.HasValue()
            || !Count.Value() || Count.Value()>WirePayloadLimit-1 || !readStreams_.contains(Id.Value())) return Invalid("host-archive-stream-request");
        return readStreams_.at(Id.Value())->Read(std::uint32_t(Ordinal.Value()),std::size_t(Count.Value()),std::move(Context));
    }
    WcxHostService::WcxHostService(std::string Binary, bool Write, std::string WriteFailure) : backend_(MakeInProcessWcxBackend(std::move(Binary), false)), write_(Write), writeFailure_(std::move(WriteFailure)) {}
    Result<QJsonObject> WcxHostService::next(Listing& Cursor, std::size_t Count, OperationContext Context)
    {
        // A step fits the reply even with the longest names. A slow archive answers after a
        // short while, so that the caller sees progress and its time limits keep their meaning.
        constexpr std::size_t Step = 16; constexpr qsizetype Budget = 512 * 1024;
        static_assert((Budget + qsizetype(Step) * ArchiveRecordLimit) * 4 / 3 + 1024 < qsizetype(WirePayloadLimit));
        const auto Started = std::chrono::steady_clock::now();
        QByteArray Records; std::size_t Listed = 0; bool End = false;
        while (!End && Listed < Count && Records.size() < Budget)
        {
            if (!Cursor.failure_) {
                auto Page = Cursor.source_->Next(std::min(Count - Listed, Step), Context);
                if (Page.HasValue()) {
                    for (const auto& Entry : Page.Value().entries_) if (auto Added = AppendArchiveRecord(Entry, Records); !Added.HasValue()) return Added.Failure();
                    Listed += Page.Value().entries_.size(); End = Page.Value().end_;
                }
                else Cursor.failure_ = Page.Failure();
            }
            // Entries read before the damage stay usable. The next call reports it.
            if (Cursor.failure_) { if (!Listed) return *Cursor.failure_; break; }
            if (std::chrono::steady_clock::now() - Started > std::chrono::milliseconds(40)) break;
        }
        return QJsonObject{{"entries", QString::fromLatin1(Records.toBase64())}, {"end", End}};
    }
    Result<QJsonObject> WcxHostService::Handle(WireKind Kind, const QJsonObject& Request, PasswordPrompt Prompt, std::optional<OperationContext> SessionContext)
    {
        if (!Request["context"].isObject()) return Invalid(); auto Context = SessionContext ? Result<OperationContext>(*SessionContext) : DecodeContext(Request["context"].toObject()); if (!Context.HasValue()) return Context.Failure();
        if (!SessionContext) Context.Value().passwordPrompt_ = std::move(Prompt);
        if (const auto Stop = Context.Value().Check({"wcx"})) return *Stop;
        if (Kind == WireKind::ArchiveOpen)
        {
            if (Request.size() != 3 || !Request["archive"].isString() || !Request["test"].isBool()) return Invalid();
            if (listings_.size() >= 16) return Error{ErrorCategory::BudgetExceeded, "host-archive-cursor-budget", {"wcx"}};
            auto Listing = backend_->Enumerate(Request["archive"].toString().toStdString(), Request["test"].toBool(), Context.Value()); if (!Listing.HasValue()) return Listing.Failure();
            const auto Id = ++serial_; listings_[Id].source_ = std::move(Listing.Value()); return QJsonObject{{"cursor", QString::number(Id)}};
        }
        if (Kind == WireKind::ArchiveNext)
        {
            auto Id = WireUnsigned(Request["cursor"]), Count = WireUnsigned(Request["count"]);
            if (Request.size() != 3 || !Id.HasValue() || !Count.HasValue() || !Count.Value() || Count.Value() > 4096 || !listings_.contains(Id.Value())) return Invalid();
            auto Page = next(listings_.at(Id.Value()), Count.Value(), std::move(Context.Value()));
            if (!Page.HasValue() || Page.Value()["end"].toBool()) listings_.erase(Id.Value());
            return Page;
        }
        if (Kind == WireKind::ArchiveRelease)
        {
            if (Request.size() != 2) return Invalid();
            const auto Key = Request.contains("archiveStream") ? "archiveStream" : Request.contains("cursor") ? "cursor" : "upload"; auto Id = WireUnsigned(Request[Key]); if (!Id.HasValue()) return Id.Failure();
            if (Request.contains("archiveStream")) readStreams_.erase(Id.Value());
            else if (Request.contains("cursor")) listings_.erase(Id.Value());
            else if (Id.Value() == upload_) { upload_ = 0; data_.clear(); hash_.clear(); streamed_.reset(); }
            return QJsonObject{{"released", true}};
        }
        if (Kind == WireKind::ArchiveExtract)
        {
            if (Request.size()==4 && Request["archive"].isString() && Request["indices"].isArray() && Request["stream"]==QJsonValue(true)) {
                if (!SessionContext) return Error{ErrorCategory::Unsupported,"archive-stream-unsupported"};
                if (readStreams_.size()>=16) return Error{ErrorCategory::BudgetExceeded,"host-archive-stream-budget"};
                std::vector<std::uint32_t> Indices;
                const auto Values=Request["indices"].toArray();
                if (Values.isEmpty() || std::size_t(Values.size())>Context.Value().EnumerationLimit()) return Invalid();
                for (const auto& Value:Values) { auto Index=WireUnsigned(Value); if (!Index.HasValue() || Index.Value()>UINT32_MAX) return Invalid(); Indices.push_back(std::uint32_t(Index.Value())); }
                auto Reader=backend_->OpenReadSession(Request["archive"].toString().toStdString(),std::move(Indices),Context.Value());
                if (!Reader.HasValue()) return Reader.Failure();
                const auto Id=++serial_; readStreams_[Id]=std::move(Reader.Value()); return QJsonObject{{"archiveStream",QString::number(Id)}};
            }

            if (Request.size() == 4 && Request["archive"].isString() && Request["output"].isString() && Request["indices"].isArray()) {
                std::vector<std::uint32_t> Indices;
                const auto Values = Request["indices"].toArray();
                if (Values.isEmpty() || std::size_t(Values.size()) > Context.Value().EnumerationLimit()) return Invalid();
                for (const auto& Value : Values) { auto Index = WireUnsigned(Value); if (!Index.HasValue() || Index.Value() > UINT32_MAX) return Invalid(); Indices.push_back(std::uint32_t(Index.Value())); }
                auto Extracted = backend_->ExtractSelected(Request["archive"].toString().toStdString(), Request["output"].toString().toStdString(), std::move(Indices), Context.Value());
                if (!Extracted.HasValue()) return Extracted.Failure(); return QJsonObject{{"complete", true}};
            }
            if (Request.size() == 4 && Request["archive"].isString() && Request["output"].isString() && Request["all"] == QJsonValue(true)) {
                auto Extracted = backend_->ExtractAll(Request["archive"].toString().toStdString(), Request["output"].toString().toStdString(), Context.Value());
                if (!Extracted.HasValue()) return Extracted.Failure(); return QJsonObject{{"complete", true}};
            }
            if (Request.size() != 4 || !Request["archive"].isString() || !Request["output"].isString() || !Request["expected"].isObject()) return Invalid();
            auto Expected = DecodeArchiveHeader(Request["expected"].toObject()); if (!Expected.HasValue()) return Expected.Failure();
            auto Extracted = backend_->Extract(Request["archive"].toString().toStdString(), Expected.Value(), Request["output"].toString().toStdString(), Context.Value());
            if (!Extracted.HasValue()) return Extracted.Failure(); return QJsonObject{{"complete", true}};
        }
        if (!write_) return Error{ErrorCategory::AccessDenied, writeFailure_, {"wcx"}};
        if (Kind == WireKind::ArchiveUpdateBegin)
        {
            if (SessionContext && Request.contains("update")) {
                if (upload_) return Error{ErrorCategory::Unavailable, "host-archive-update-busy", {"wcx"}, {}, true};
                auto Header = DecodeArchiveUpdate(Request["update"].toObject());
                auto Added = WireUnsigned(Request["added"]), Removed = WireUnsigned(Request["removed"]);
                auto Origins = WireUnsigned(Request.contains("origins") ? Request["origins"] : QJsonValue("0"));
                auto Reused = WireUnsigned(Request.contains("reused") ? Request["reused"] : QJsonValue("0"));
                auto Sources = WireUnsigned(Request.contains("sources") ? Request["sources"] : QJsonValue("0"));
                if (Request.size() != 4 + Request.contains("origins") + Request.contains("reused") + Request.contains("sources") || !Header.HasValue() || !Added.HasValue() || !Removed.HasValue() || !Origins.HasValue() || !Reused.HasValue() || !Sources.HasValue()
                    || (Origins.Value() && Origins.Value() != Added.Value()) || (Reused.Value() && Reused.Value() != Added.Value())
                    || (Sources.Value() && Sources.Value() != Added.Value())
                    || !Header.Value().add_.empty() || !Header.Value().remove_.empty() || !Header.Value().metadataOrigins_.empty() || !Header.Value().reuseData_.empty() || !Header.Value().sourcePaths_.empty()) return Invalid();
                streamed_ = std::move(Header.Value()); added_ = Added.Value(); removed_ = Removed.Value(); origins_ = Origins.Value(); reused_ = Reused.Value(); received_ = 0;
                sources_ = Sources.Value();
                upload_ = ++serial_; return QJsonObject{{"upload", QString::number(upload_)}};
            }
            auto Size = WireUnsigned(Request["size"]);
            if (Request.size() != 3 || !Size.HasValue() || !Size.Value() || Size.Value() > 128ULL * 1024 * 1024 || !Request["sha256"].isString() || Request["sha256"].toString().size() != 64) return Invalid();
            if (upload_) return Error{ErrorCategory::Unavailable, "host-archive-update-busy", {"wcx"}, {}, true};
            upload_ = ++serial_; uploadSize_ = Size.Value(); hash_ = Request["sha256"].toString().toLatin1(); data_.clear();
            return QJsonObject{{"upload", QString::number(upload_)}};
        }
        auto Id = WireUnsigned(Request["upload"]); if (!Id.HasValue() || !upload_ || Id.Value() != upload_) return Invalid();
        if (Kind == WireKind::ArchiveUpdateData)
        {
            if (streamed_) return Invalid("host-archive-update-protocol");
            auto Offset = WireUnsigned(Request["offset"]);
            if (Request.size() != 4 || !Offset.HasValue() || Offset.Value() != std::uint64_t(data_.size()) || !Request["data"].isString() || Request["data"].toString().size() > 65536) return Invalid();
            const auto Encoded = Request["data"].toString().toLatin1(); const auto Bytes = QByteArray::fromBase64(Encoded, QByteArray::AbortOnBase64DecodingErrors);
            if (Bytes.isEmpty() || Bytes.toBase64() != Encoded || std::uint64_t(data_.size() + Bytes.size()) > uploadSize_) return Invalid();
            data_.append(Bytes); return QJsonObject{{"received", QString::number(data_.size())}};
        }
        if (Kind != WireKind::ArchiveUpdateApply || Request.size() != 2) return Invalid();
        if (streamed_) {
            if (streamed_->add_.size() != added_ || streamed_->remove_.size() != removed_ || streamed_->metadataOrigins_.size() != origins_ || streamed_->reuseData_.size() != reused_ || streamed_->sourcePaths_.size() != sources_) return Invalid("host-archive-update-count");
            auto Update = std::move(*streamed_); streamed_.reset(); upload_ = 0;
            auto Applied = backend_->Update(std::move(Update), Context.Value()); if (!Applied.HasValue()) return Applied.Failure();
            return QJsonObject{{"complete", true}};
        }
        upload_ = 0; auto Bytes = std::exchange(data_, {});
        if (std::uint64_t(Bytes.size()) != uploadSize_ || hc::crypto::Sha256::Hash(Bytes).toHex() != hash_) return Invalid("host-archive-update-integrity");
        QJsonParseError Error; const auto Document = QJsonDocument::fromJson(Bytes, &Error);
        if (Error.error != QJsonParseError::NoError || !Document.isObject()) return Invalid();
        auto Update = DecodeArchiveUpdate(Document.object()); if (!Update.HasValue()) return Update.Failure();
        auto Applied = backend_->Update(std::move(Update.Value()), Context.Value()); if (!Applied.HasValue()) return Applied.Failure();
        return QJsonObject{{"complete", true}};
    }
    Result<QJsonObject> WcxHostService::AppendBinary(const QJsonObject& Request, const QByteArray& Bytes, OperationContext Context)
    {
        if (const auto Stop = Context.Check({"wcx"})) return *Stop;
        auto Id = WireUnsigned(Request["upload"]), Offset = WireUnsigned(Request["offset"]);
        if (streamed_) {
            if (!write_ || Request.size() != 2 || !Id.HasValue() || Id.Value() != upload_ || !Offset.HasValue() || Offset.Value() != received_
                || Bytes.isEmpty() || Bytes.size() > WirePayloadLimit / 2) return Invalid();
            const auto Page = QJsonDocument::fromJson(Bytes);
            if (!Page.isObject() || Page.object().size() != 2 + bool(origins_) + bool(reused_) + bool(sources_) || !Page["add"].isArray() || !Page["remove"].isArray()) return Invalid();
            std::vector<std::string> Added, Removed, Origins, Sources;
            for (const auto& [Key, Names] : {std::pair{"add", &Added}, {"remove", &Removed}})
                for (const auto& Name : Page[Key].toArray()) {
                    if (!Name.isString() || Name.toString().isEmpty() || Name.toString().size() > 4096 || Name.toString().contains(QChar::Null)) return Invalid();
                    Names->push_back(Name.toString().toStdString());
                }
            if (origins_) {
                if (!Page["origins"].isArray() || Page["origins"].toArray().size() != qsizetype(Added.size())) return Invalid();
                for (const auto& Name : Page["origins"].toArray()) {
                    if (!Name.isString() || Name.toString().size() > 4096 || Name.toString().contains(QChar::Null)) return Invalid();
                    Origins.push_back(Name.toString().toStdString());
                }
            }
            std::vector<bool> Reused;
            if (reused_) {
                if (!Page["reused"].isArray() || Page["reused"].toArray().size() != qsizetype(Added.size())) return Invalid();
                for (const auto Flag : Page["reused"].toArray()) { if (!Flag.isBool()) return Invalid(); Reused.push_back(Flag.toBool()); }
            }
            if (Reused.size() > reused_ - streamed_->reuseData_.size()) return Invalid();
            if (sources_) {
                if (!Page["sources"].isArray() || Page["sources"].toArray().size() != qsizetype(Added.size())) return Invalid();
                for (const auto Path : Page["sources"].toArray()) {
                    if (!Path.isString() || Path.toString().isEmpty() || Path.toString().size() > 32768 || Path.toString().contains(QChar::Null)) return Invalid();
                    Sources.push_back(Path.toString().toStdString());
                }
                if (Sources.size() > sources_ - streamed_->sourcePaths_.size()) return Invalid();
            }
            if (Added.size() > added_ - streamed_->add_.size() || Removed.size() > removed_ - streamed_->remove_.size()
                || Origins.size() > origins_ - streamed_->metadataOrigins_.size()
                || uint64_t(Bytes.size()) > UINT64_MAX - received_) return Invalid();
            streamed_->add_.insert(streamed_->add_.end(), std::make_move_iterator(Added.begin()), std::make_move_iterator(Added.end()));
            streamed_->remove_.insert(streamed_->remove_.end(), std::make_move_iterator(Removed.begin()), std::make_move_iterator(Removed.end()));
            streamed_->metadataOrigins_.insert(streamed_->metadataOrigins_.end(), std::make_move_iterator(Origins.begin()), std::make_move_iterator(Origins.end()));
            streamed_->reuseData_.insert(streamed_->reuseData_.end(), Reused.begin(), Reused.end());
            streamed_->sourcePaths_.insert(streamed_->sourcePaths_.end(), std::make_move_iterator(Sources.begin()), std::make_move_iterator(Sources.end()));
            received_ += Bytes.size(); return QJsonObject{{"received", QString::number(received_)}};
        }
        if (!write_ || Request.size() != 2 || !Id.HasValue() || !Offset.HasValue() || !upload_ || Id.Value() != upload_
            || Offset.Value() != std::uint64_t(data_.size()) || Bytes.isEmpty() || Bytes.size() > WirePayloadLimit / 2
            || std::uint64_t(data_.size()) > uploadSize_ || std::uint64_t(Bytes.size()) > uploadSize_ - std::uint64_t(data_.size())) return Invalid();
        data_.append(Bytes); return QJsonObject{{"received", QString::number(data_.size())}};
    }
}
