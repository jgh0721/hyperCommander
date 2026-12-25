#include "hostedArchiveBackend.hpp"
#include "archiveCodec.hpp"
#include "../commonLibs/Qt/sha256.hpp"
#include <QJsonDocument>
#include <QJsonArray>
#include <QScopeGuard>

namespace hc::plugins
{
    using namespace storage;
    namespace
    {
        Error Invalid() { return {ErrorCategory::InvalidRequest, "host-archive-response", {"wcx"}}; }
        OperationContext CleanupContext() { OperationContext Context; Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(250); return Context; }
        class Listing final : public IArchiveListing
        {
        public:
            Listing(std::shared_ptr<PluginProcess> Process, std::uint64_t Id) : process_(std::move(Process)), id_(Id) {}
            ~Listing() override { if (!end_) { auto Context = CleanupContext(); process_->ArchiveCall(WireKind::ArchiveRelease, {{"cursor", QString::number(id_)}, {"context", EncodeContext(Context)}}, Context); } }
            Result<ArchivePage> Next(std::size_t Count, OperationContext Context) override
            {
                if (!Count || !Context.maxPageItems_) return Error{ErrorCategory::InvalidRequest, "zero-page-size", {"wcx"}};
                if (end_) return ArchivePage{{}, true};
                auto Result = process_->ArchiveCall(WireKind::ArchiveNext, {{"cursor", QString::number(id_)}, {"count", QString::number(std::min({Count, Context.maxPageItems_, std::size_t{4096}}))}, {"context", EncodeContext(Context)}}, Context);
                if (!Result.HasValue()) return Result.Failure(); const auto& Object = Result.Value();
                if (Object.size() != 2 || !Object["entries"].isString() || !Object["end"].isBool()) return Invalid();
                const auto Records = QByteArray::fromBase64Encoding(Object["entries"].toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors); if (!Records) return Invalid();
                auto Entries = DecodeArchiveRecords(*Records); if (!Entries.HasValue()) return Entries.Failure();
                ArchivePage Page{std::move(Entries.Value()), Object["end"].toBool()};
                if (Page.entries_.size() > std::min(Count, Context.maxPageItems_) || (Page.entries_.empty() && !Page.end_)) return Invalid(); end_ = Page.end_; return Page;
            }
        private:
            std::shared_ptr<PluginProcess> process_;
            std::uint64_t id_;
            bool end_ = false;
        };
        class StreamReader final : public IArchiveReadSession {
        public:
            StreamReader(std::shared_ptr<PluginProcess> Process,std::uint64_t Id,PasswordPrompt Prompt):process_(std::move(Process)),id_(Id),prompt_(std::move(Prompt)) {}
            ~StreamReader() override { auto Context=CleanupContext(); process_->ArchiveCall(WireKind::ArchiveRelease,{{"archiveStream",QString::number(id_)},{"context",EncodeContext(Context)}},Context); }
            Result<ReadChunk> Read(std::uint32_t Ordinal,std::size_t Count,OperationContext Context) override { if (!Context.passwordPrompt_) Context.passwordPrompt_=prompt_; return process_->ReadArchiveStream(id_,Ordinal,Count,std::move(Context)); }
        private:
            std::shared_ptr<PluginProcess> process_; std::uint64_t id_; PasswordPrompt prompt_;
        };
        class Backend final : public IArchiveBackend
        {
        public:
            explicit Backend(std::shared_ptr<PluginProcess> Process) : process_(std::move(Process)) {}
            Result<std::unique_ptr<IArchiveListing>> Enumerate(std::string Archive, bool Test, OperationContext Context) override
            {
                if (!process_) return Invalid();
                auto Result = process_->ArchiveCall(WireKind::ArchiveOpen, {{"archive", QString::fromStdString(Archive)}, {"test", Test}, {"context", EncodeContext(Context)}}, Context);
                if (!Result.HasValue()) return Result.Failure(); if (Result.Value().size() != 1) return Invalid(); auto Id = WireUnsigned(Result.Value()["cursor"]);
                if (!Id.HasValue() || !Id.Value()) return Invalid(); return std::unique_ptr<IArchiveListing>(new Listing(process_, Id.Value()));
            }
            Result<Unit> Extract(std::string Archive, ArchiveHeader Expected, std::string Output, OperationContext Context) override
            {
                if (!process_) return Invalid();
                auto Result = process_->ArchiveCall(WireKind::ArchiveExtract, {{"archive", QString::fromStdString(Archive)}, {"expected", EncodeArchiveHeader(Expected)}, {"output", QString::fromStdString(Output)}, {"context", EncodeContext(Context)}}, Context);
                if (!Result.HasValue()) return Result.Failure(); return Result.Value().size() == 1 && Result.Value()["complete"].toBool() ? storage::Result<Unit>(Unit{}) : storage::Result<Unit>(Invalid());
            }
            Result<Unit> ExtractAll(std::string Archive, std::string Directory, OperationContext Context) override
            {
                if (!process_) return Invalid();
                auto Result = process_->ArchiveCall(WireKind::ArchiveExtract, {{"archive", QString::fromStdString(Archive)},
                    {"output", QString::fromStdString(Directory)}, {"all", true}, {"context", EncodeContext(Context)}}, Context);
                if (!Result.HasValue()) return Result.Failure();
                return Result.Value().size() == 1 && Result.Value()["complete"].toBool() ? storage::Result<Unit>(Unit{}) : storage::Result<Unit>(Invalid());
            }
            Result<Unit> ExtractSelected(std::string Archive, std::string Directory, std::vector<std::uint32_t> Indices, OperationContext Context) override {
                if (!process_) return Invalid();
                QJsonArray Values; for (auto Index : Indices) Values.append(QString::number(Index));
                auto Reply = process_->ArchiveCall(WireKind::ArchiveExtract, {{"archive", QString::fromStdString(Archive)},
                    {"output", QString::fromStdString(Directory)}, {"indices", Values}, {"context", EncodeContext(Context)}}, Context);
                if (!Reply.HasValue()) return Reply.Failure();
                return Reply.Value().size() == 1 && Reply.Value()["complete"].toBool() ? storage::Result<Unit>(Unit{}) : storage::Result<Unit>(Invalid());
            }
            Result<std::unique_ptr<IArchiveReadSession>> OpenReadSession(std::string Archive,std::vector<std::uint32_t> Indices,OperationContext Context) override {
                if (!process_ || process_->Session().epoch_.empty()) return Error{ErrorCategory::Unsupported,"archive-stream-unsupported"};
                QJsonArray Values; for (auto Index:Indices) Values.append(QString::number(Index));
                auto Reply=process_->ArchiveCall(WireKind::ArchiveExtract,{{"archive",QString::fromStdString(Archive)},{"indices",Values},{"stream",true},{"context",EncodeContext(Context)}},Context);
                if (!Reply.HasValue()) return Reply.Failure(); auto Id=WireUnsigned(Reply.Value()["archiveStream"]);
                if (Reply.Value().size()!=1 || !Id.HasValue() || !Id.Value()) return Invalid();
                return std::unique_ptr<IArchiveReadSession>(new StreamReader(process_,Id.Value(),Context.passwordPrompt_));
            }
            Result<Unit> Update(ArchiveUpdate Request, OperationContext Context) override
            {
                if (!process_) return Invalid();
                if (process_->ArchiveOptionsVersion() < 3 && QString::fromStdString(Request.archive_).endsWith(".zipx", Qt::CaseInsensitive))
                    return Error{ErrorCategory::Unsupported, "zipx-options-version"};
                if (!Request.sourcePaths_.empty() && process_->ArchiveOptionsVersion() < 2) return Error{ErrorCategory::Unsupported, "archive-direct-input-version"};
                if ((Request.createNew_ || (Request.creation_ && Request.creation_->advanced_)) && process_->ArchiveOptionsVersion() < 1)
                    return Error{ErrorCategory::Unsupported, "archive-create-options-version"};
                if ((!Request.metadataOrigins_.empty() && Request.metadataOrigins_.size() != Request.add_.size()) || (!Request.reuseData_.empty() && Request.reuseData_.size() != Request.add_.size())) return Invalid();
                if (!Request.sourcePaths_.empty() && Request.sourcePaths_.size() != Request.add_.size()) return Invalid();
                if (!process_->Session().epoch_.empty()) {
                    // Names are streamed below; avoid duplicating large vectors.
                    ArchiveUpdate Header{Request.archive_, Request.inputDirectory_, {}, {}, Request.maxOutputBytes_, Request.encrypt_, Request.creation_};
                    Header.createNew_ = Request.createNew_;
                    QJsonObject Begin{{"update", EncodeArchiveUpdate(Header)}, {"added", QString::number(Request.add_.size())},
                        {"removed", QString::number(Request.remove_.size())}, {"context", EncodeContext(Context)}};
                    if (!Request.metadataOrigins_.empty()) Begin["origins"] = QString::number(Request.metadataOrigins_.size());
                    if (!Request.reuseData_.empty()) Begin["reused"] = QString::number(Request.reuseData_.size());
                    if (!Request.sourcePaths_.empty()) Begin["sources"] = QString::number(Request.sourcePaths_.size());
                    auto Begun = process_->ArchiveCall(WireKind::ArchiveUpdateBegin, Begin, Context);
                    if (!Begun.HasValue()) return Begun.Failure(); auto Id = WireUnsigned(Begun.Value()["upload"]); if (!Id.HasValue() || !Id.Value()) return Invalid();
                    auto Cleanup = qScopeGuard([&] { auto Clean = CleanupContext(); process_->ArchiveCall(WireKind::ArchiveRelease, {{"upload", QString::number(Id.Value())}, {"context", EncodeContext(Clean)}}, Clean); });
                    uint64_t Offset = 0;
                    for (const auto& [Key, Names] : {std::pair{"add", &Request.add_}, {"remove", &Request.remove_}}) {
                        for (size_t Row = 0; Row < Names->size();) {
                            QJsonArray Page, Origins, Reused, Sources; qsizetype Size = 0;
                            while (Row < Names->size() && Size < 24 * 1024) {
                                if (Names == &Request.add_ && !Request.metadataOrigins_.empty()) {
                                    const auto Origin = QString::fromStdString(Request.metadataOrigins_[Row]);
                                    if (Origin.size() > 4096 || Origin.contains(QChar::Null)) return Invalid();
                                    Size += QJsonDocument(QJsonArray{Origin}).toJson(QJsonDocument::Compact).size(); Origins.append(Origin);
                                }
                                if (Names == &Request.add_ && !Request.reuseData_.empty()) { Reused.append(bool(Request.reuseData_[Row])); Size += 6; }
                                if (Names == &Request.add_ && !Request.sourcePaths_.empty()) {
                                    const auto Path = QString::fromStdString(Request.sourcePaths_[Row]);
                                    if (Path.isEmpty() || Path.size() > 32768 || Path.contains(QChar::Null)) return Invalid();
                                    Size += QJsonDocument(QJsonArray{Path}).toJson(QJsonDocument::Compact).size(); Sources.append(Path);
                                }
                                const auto Name = QString::fromStdString((*Names)[Row++]);
                                if (Name.size() > 4096 || Name.contains(QChar::Null)) return Invalid();
                                Size += QJsonDocument(QJsonArray{Name}).toJson(QJsonDocument::Compact).size(); Page.append(Name);
                            }
                            QJsonObject Packet{{"add", QJsonArray{}}, {"remove", QJsonArray{}}}; Packet[Key] = Page;
                            if (!Request.metadataOrigins_.empty()) Packet["origins"] = Origins;
                            if (!Request.reuseData_.empty()) Packet["reused"] = Reused;
                            if (!Request.sourcePaths_.empty()) Packet["sources"] = Sources;
                            const auto Bytes = QJsonDocument(Packet).toJson(QJsonDocument::Compact);
                            auto Written = process_->ArchiveData({{"upload", QString::number(Id.Value())}, {"offset", QString::number(Offset)}}, Bytes, Context);
                            if (!Written.HasValue()) return Written.Failure(); Offset += Bytes.size();
                            auto Received = WireUnsigned(Written.Value()["received"]); if (!Received.HasValue() || Received.Value() != Offset) return Invalid();
                        }
                    }
                    auto Applied = process_->ArchiveCall(WireKind::ArchiveUpdateApply, {{"upload", QString::number(Id.Value())}, {"context", EncodeContext(Context, 3600000)}}, Context);
                    if (!Applied.HasValue()) return Applied.Failure(); Cleanup.dismiss();
                    return Applied.Value()["complete"].toBool() ? Result<Unit>(Unit{}) : Result<Unit>(Invalid());
                }
                const auto Bytes = QJsonDocument(EncodeArchiveUpdate(Request)).toJson(QJsonDocument::Compact);
                if (Bytes.size() > 128 * 1024 * 1024) return Error{ErrorCategory::BudgetExceeded, "host-archive-update-budget", {"wcx"}};
                auto Begun = process_->ArchiveCall(WireKind::ArchiveUpdateBegin, {{"size", QString::number(Bytes.size())}, {"sha256", QString::fromLatin1(hc::crypto::Sha256::Hash(Bytes).toHex())}, {"context", EncodeContext(Context)}}, Context);
                if (!Begun.HasValue()) return Begun.Failure(); auto Id = WireUnsigned(Begun.Value()["upload"]); if (!Id.HasValue() || !Id.Value()) return Invalid();
                auto Cleanup = qScopeGuard([&] { auto CleanContext = CleanupContext(); process_->ArchiveCall(WireKind::ArchiveRelease, {{"upload", QString::number(Id.Value())}, {"context", EncodeContext(CleanContext)}}, CleanContext); });
                for (qsizetype Offset = 0; Offset < Bytes.size(); Offset += 48 * 1024)
                {
                    auto Written = process_->ArchiveData({{"upload", QString::number(Id.Value())}, {"offset", QString::number(Offset)}}, Bytes.mid(Offset, 48 * 1024), Context);
                    if (!Written.HasValue()) return Written.Failure(); auto Received = WireUnsigned(Written.Value()["received"]);
                    if (!Received.HasValue() || Received.Value() != std::uint64_t(std::min(Offset + 48 * 1024, Bytes.size()))) return Invalid();
                }
                auto Applied = process_->ArchiveCall(WireKind::ArchiveUpdateApply, {{"upload", QString::number(Id.Value())}, {"context", EncodeContext(Context, 3600000)}}, Context);
                if (!Applied.HasValue()) return Applied.Failure(); Cleanup.dismiss();
                return Applied.Value().size() == 1 && Applied.Value()["complete"].toBool() ? Result<Unit>(Unit{}) : Result<Unit>(Invalid());
            }
        private:
            std::shared_ptr<PluginProcess> process_;
        };
    }
    std::shared_ptr<IArchiveBackend> MakeHostedArchiveBackend(std::shared_ptr<PluginProcess> Process) { return std::make_shared<Backend>(std::move(Process)); }
}
