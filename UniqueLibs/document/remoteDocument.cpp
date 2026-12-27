#include "stdafx.h"
#include "remoteDocument.hpp"
#include "UniqueLibs/video/videoFormats.hpp"
#include "peerPatch.hpp"
#include "remoteSource.hpp"

/// 모듈
#include "archiveDraftDirectory.hpp"
#include "text/TextScale.h"
#include "core/AppSettings.h"

/// 고유 라이브러리
#include "UniqueLibs/qtArchivePassword.hpp"
#include "UniqueLibs/remote/ui/questions.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/scratchSession.hpp"
#include "pluginHost/imageArchiveTransport.hpp"

/// 공통 라이브러리
#include "commonLibs/document/documentFormatSupport.hpp"
#include "commonLibs/storage/materializedContent.hpp"
#include "commonLibs/Qt/sha256.hpp"
#include "commonLibs/remote/storage/computers.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QTemporaryFile>
#include <QDateTime>
#include <QJsonDocument>
#include <QDir>

namespace hc::document
{
    using namespace storage;
    std::shared_ptr<RemoteDocument> RemoteDocument::Start(QWidget *Owner, const QString &Path,
        const QJsonObject &Prefix, std::stop_token Stop, bool Deferred)
    {
        if (!RemotePath(Path)) return {};
        auto Doc = std::make_shared<RemoteDocument>();
        Doc->path_ = Path;
        AppSettings Preferences;
        const auto Key = QStringLiteral("common/askLargeOriginalOnly");
        Doc->largeOnly_ = !Preferences.contains(Key) || Preferences.value(Key).toBool();
        auto &Server = Doc->server_;
        Server.id_ = Path.section('/', 2, 2);
        const auto Directory = DocumentConfigDirectory();
        auto Profiles = settings::Repository(Directory).Read(settings::Section::Connections).toObject();
        Server.peer_ = Path.startsWith("hc://");
        if (Server.peer_) {
            for (const auto &PC : remote::peer::Computers(Directory))
                if (PC.id_ == Server.id_) Doc->name_ = PC.name_;
        } else for (const auto &Value : Profiles["items"].toArray()) {
            const auto Item = Value.toObject();
            if (Item["id"] != Server.id_) continue;
            Doc->name_ = Item["name"].toString();
            Doc->user_ = Item["user"].toString();
            Doc->canCount_ = Item["advanced"].toObject()["allowExec"].toBool(true);
            Server.charset_ = Item["advanced"].toObject()["charset"].toString("UTF-8").toLatin1();
            break;
        }
        Doc->display_ = remote::Display(*remote::Parse(Path), {}, Server.charset_, true).mid(1);
        if (Doc->name_.isEmpty()) Doc->name_ = Server.id_;
        // 복구 본문은 서버가 없어도 열고 첫 저장을 요청할 때 인증한다.
        if (Deferred) return Doc;
        if (Prefix.contains("remoteId")) {
            Doc->prefix_ = Prefix;
            Doc->pipe_ = HostedPipe();
            return Doc;
        }
        // HC 안의 뷰어는 연결을 갖지 않는다. 읽을 때 HC 에 이 파일을 열어 달라고 한다.
        if (Server.peer_ && !(Doc->pipe_ = HostedPipe()).isEmpty()) return Doc;
        Server.client_ = SharedRemoteClient();
        if (Server.peer_) {
            Server.password_ = plugins::PromptArchivePassword;
            if (!passwords::ArchiveLocation) passwords::ArchiveLocation = [Directory](const QString &Place) {
                const auto At = remote::Parse(Place);
                QString Name;
                for (const auto &PC : remote::peer::Computers(Directory))
                    if (PC.id_ == Place.section('/', 2, 2)) Name = PC.name_;
                return At ? remote::Display(*At, Name, {}, true) : Place;
            };
            return Doc;
        }
        Doc->open_ = Server.client_->Submit({"open", Server.id_});
        auto Cancel = std::make_shared<std::stop_callback<std::function<void()>>>(Stop,
            [Client = Server.client_, Id = Doc->open_->id_] { Client->Cancel(Id); });
        remote::ui::Watch(Owner, Server.client_, *Doc->open_, Profiles, [Cancel](const remote::Frame &) {});
        return Doc;
    }

    Result<LocalSaveResult> RemoteDocument::Save(const QString &Destination, const EntrySnapshot &Original,
        const QByteArray &Hash, const std::optional<TextSnapshot> &Snapshot, const QByteArray &Bytes,
        OperationContext Context, bool Replace) const
    {
        if (!server_.client_ || !RemotePath(Destination) || server_.peer_ != Destination.startsWith("hc://"))
            return Error{ErrorCategory::InvalidRequest, "document-save-target-invalid"};
        const auto Location = *remote::Parse(Destination);
        if (Destination.section('/', 2, 2) != server_.id_)
            return Error{ErrorCategory::InvalidRequest, "document-save-target-invalid"};
        if (Snapshot && !Snapshot->SerializationError().empty())
            return Error{ErrorCategory::InvalidRequest, Snapshot->SerializationError()};
        if (server_.peer_ && Destination == path_)
            return PeerCopy::Save(*this, Original, Hash, Snapshot, Bytes, Context, Replace);
        auto Reader = remote::MakeReader(server_);
        DestinationExpectation Expected;
        std::optional<remote::SaveBaseline> Base;
        if (Replace) {
            if (Original.id_.revision_) Expected = {true, Original.id_.revision_};
            else {
                auto Current = Reader->Resolve(Location, Context).get();
                if (!Current.HasValue()) return Current.Failure();
                Expected = {true, Current.Value().id_.revision_};
            }
        } else if (path_ == Destination) {
            if (Hash.size() != 32)
                return Error{ErrorCategory::StaleRevision, "document-external-content-change"};
            if (Original.id_.revision_) {
                Expected = {true, Original.id_.revision_};
                Base = remote::SaveBaseline{Hash, Original.size_, observed_};
            } else {
                // 저장 뒤 조회에 실패했거나 오프라인에서 복구한 경우다. 시각과 무관하게
                // 저장소가 교체 직전에 이 버전의 해시를 확인하도록 관찰 시각을 비운다.
                auto Current = Reader->Resolve(Location, Context).get();
                if (!Current.HasValue()) return Current.Failure();
                if (!Current.Value().id_.revision_ || Current.Value().directory_)
                    return Error{ErrorCategory::StaleRevision, "document-external-content-change"};
                Expected = {true, Current.Value().id_.revision_};
                Base = remote::SaveBaseline{Hash, Current.Value().size_, 0};
            }
        }
        auto Writer = remote::MakeWriter(server_, Base);
        const auto Size = Snapshot ? Snapshot->SerializedSize() : std::uint64_t(Bytes.size());
        const auto Source = [&](const DocumentWriteChunk &Write) {
            if (!Snapshot) return Write(std::as_bytes(std::span(Bytes.constData(), size_t(Bytes.size()))));
            return Snapshot->ForEachSerialized([&](std::string_view Part) {
                return Write(std::as_bytes(std::span(Part.data(), Part.size())));
            });
        };
        std::string OutputHash;
        auto Saved = SaveDocumentStream(*Writer, Location, Expected, Size, Source, Context, &OutputHash);
        if (!Saved.HasValue()) return Saved.Failure();
        LocalSaveResult Output;
        Output.receipt_ = std::move(Saved.Value());
        Output.hash_ = QByteArray::fromHex(QByteArray::fromStdString(OutputHash));
        auto Fresh = Reader->Resolve(Location, Context.Bounded()).get();
        if (Fresh.HasValue()) Output.source_ = Fresh.Value();
        else Output.receipt_.cleanupErrors_.push_back(Fresh.Failure());
        return Output;
    }

    Result<QCborMap> RemoteDocument::Picture(bool Pdf, int Page, QSize Output, QRect Tile, OperationContext C) const
    {
        const Error Bad{ErrorCategory::InvalidRequest, "view.range"};
        auto Op = Pdf ? QStringLiteral("view.pdf") : QStringLiteral("view.tile");
        if (!prefix_.isEmpty()) {
            auto Reply = plugins::CallImageArchive(pipe_, {{"op", Op}, {"id", prefix_["remoteId"]},
                {"generation", prefix_["generation"].toInteger()}, {"offset", 0}, {"width", Output.width()},
                {"height", Output.height()}, {"x", Tile.x()}, {"y", Tile.y()}, {"page", Page},
                {"dx", Tile.width()}, {"dy", Tile.height()}}, C);
            if (!Reply.HasValue()) return Reply.Failure();
            auto M = remote::Decode(Reply.Value().bytes_);
            if (!M) return Bad;
            return *M;
        }
        if (!entry_.id_.revision_) return Bad;
        auto Token = entry_.hints_.contains("linkReadToken") ? entry_.hints_.at("linkReadToken") : entry_.id_.revision_->token_;
        auto Reply = server_.Call(Op, {{1, path_}, {3, Output.width()}, {4, Output.height()},
            {5, QByteArray::fromStdString(Token)}, {6, Tile.x()}, {7, Tile.y()}, {8, Page}, {9, Tile.width()}, {10, Tile.height()}}, C);
        if (!Reply.HasValue()) return Reply.Failure();
        return Reply.Value().fields_;
    }

    Result<PeerSheet> RemoteDocument::Sheet(bool Pdf, int Page, OperationContext C) const
    {
        auto Reply = Picture(Pdf, Page, QSize(0, 0), {}, C);
        if (!Reply.HasValue()) return Reply.Failure();
        auto &M = Reply.Value();
        auto W = M.value(1).toInteger(), H = M.value(2).toInteger(), Pages = M.value(3).toInteger();
        auto Glyphs = M.value(7).toByteArray();
        const Error Bad{ErrorCategory::InvalidRequest, "view.range"};
        if (W < 1 || H < 1 || W > 32768 || H > 32768 || Pages <= Page || Pages > 10000
            || Glyphs.size() % 20 || Glyphs.size() > 8192 * 20) return Bad;
        PeerSheet Result;
        Result.original_ = QSize(int(W), int(H));
        Result.pages_ = int(Pages);
        Result.page_ = Page;
        Result.pdf_ = Pdf;
        for (int I = 0; I < Glyphs.size(); I += 20) {
            qint32 G[5]{};
            memcpy(G, Glyphs.constData() + I, sizeof(G));
            auto Ch = char32_t(G[0]);
            if (Ch > 0x10ffff || (Ch >= 0xd800 && Ch <= 0xdfff)) return Bad;
            auto Box = QRectF(QPointF(G[1] / 1000., G[2] / 1000.), QPointF(G[3] / 1000., G[4] / 1000.)).normalized();
            for (auto Unit : QString::fromUcs4(&Ch, 1)) {
                Result.text_.append(Unit);
                Result.boxes_.append(Box.intersected(QRectF(0, 0, W, H)));
            }
        }
        return Result;
    }

    Result<RemoteDocument::Page> RemoteDocument::PeerPage(qint64 At, const QString& Encoding,
        OperationContext Context, const QString& Pattern, bool IgnoreCase, std::atomic<qint64>* Progress) const
    {
        const Error Bad{ErrorCategory::InvalidRequest, "view.range"};
        const auto Size = ranges_->Size();
        while (At >= 0 && At <= Size) {
            QCborMap M;
            if (!prefix_.isEmpty()) {
                auto Reply = plugins::CallImageArchive(pipe_, {{"op", "view.page"}, {"id", prefix_["remoteId"]},
                    {"generation", prefix_["generation"].toInteger()}, {"offset", At}, {"encoding", Encoding},
                    {"pattern", Pattern}, {"ignoreCase", IgnoreCase}}, Context);
                if (!Reply.HasValue()) return Reply.Failure();
                auto Fields = remote::Decode(Reply.Value().bytes_);
                if (!Fields) return Bad;
                M = *Fields;
            } else {
                if (!entry_.id_.revision_) return Bad;
                auto Token = entry_.hints_.contains("linkReadToken") ? entry_.hints_.at("linkReadToken") : entry_.id_.revision_->token_;
                auto Reply = server_.Call("view.lines", {{1, path_}, {3, At}, {4, Encoding},
                    {5, QByteArray::fromStdString(Token)}, {6, Pattern}, {7, IgnoreCase}}, Context);
                if (!Reply.HasValue()) return Reply.Failure();
                M = Reply.Value().fields_;
            }
            if (M.contains(7)) {
                auto Next = M.value(7).toInteger(-1);
                if (Pattern.isEmpty() || Next < At || Next > Size) return Bad;
                if (Next == Size) return Error{ErrorCategory::NotFound, "view.no-match"};
                if (Next == At) return Bad;
                if (Progress) *Progress = Next;
                At = Next;
                continue;
            }
            auto Start = M.value(1).toInteger(-1), Target = M.value(5).toInteger(-1);
            auto Base = M.value(4).toInteger(-1), Length = M.value(6).toInteger(-1);
            TextInput Input;
            Input.path_ = path_;
            Input.source_ = entry_;
            Input.bytes_ = M.value(2).toByteArray();
            if (Start < 0 || Start > Size || Target < Start || Target - Start > Input.bytes_.size()
                || Input.bytes_.isEmpty() || Input.bytes_.size() > Size - Start || Input.bytes_.size() > 131072
                || Base < 0 || Base > Start || Length < 0 || Length > 524288) return Bad;
            Input.prefixTotal_ = Size;
            Input.hash_ = crypto::Sha256::Hash(Input.bytes_);
            ranges_->RecordPage(Input.bytes_.size());
            auto Decoded = DecodeTextInput(std::move(Input), M.value(3).toString());
            if (!Decoded.HasValue()) return Decoded.Failure();
            return Page{Start, Target, int(Length), std::move(Decoded.Value()), Base};
        }
        return Bad;
    }

    Result<qint64> RemoteDocument::Lines(qint64 Offset, OperationContext Context) const
    {
        if (Offset == 0) return qint64(0);
        if (!canCount_) return Error{ErrorCategory::Unsupported, "view.lines"};
        if (!prefix_.isEmpty()) {
            auto Reply = plugins::CallImageArchive(pipe_, {{"op", "view.lines"}, {"id", prefix_["remoteId"]}, {"generation", prefix_["generation"].toInteger()}, {"offset", Offset}}, Context);
            if (!Reply.HasValue()) return Reply.Failure();
            return Reply.Value().json_["lines"].toInteger(-1);
        }
        if (!entry_.id_.revision_) return Error{ErrorCategory::Unsupported, "view.lines"};
        auto Reply = server_.Call("view.lines", {{1, path_}, {3, Offset},
            {5, QByteArray::fromStdString(entry_.id_.revision_->token_)}}, Context);
        if (!Reply.HasValue()) return Reply.Failure();
        return Reply.Value().fields_.value(1).toInteger(-1);
    }

    Result<TextInput> RemoteDocument::Read(OperationContext Context, bool Viewer, bool Confirmed,
                                           LargeTextOptions Large, const QString &Encoding)
    {
        observed_ = QDateTime::currentMSecsSinceEpoch();
        const auto Location = *remote::Parse(path_);
        remote::ViewRanges::Fetch Fetch;
        std::shared_ptr<ProviderContentSource> Direct;
        if (open_ || (server_.peer_ && server_.client_)) {
            if (open_) {
                const auto Reply = open_->result_.result();
                if (Reply.kind_ != remote::Kind::Response) {
                    auto Why = remote::Error::Parse(Reply.Fields());
                    return Error{ErrorCategory::Unavailable, Why ? Why->code_.toStdString() : "link.failed"};
                }
                server_.generation_ = Reply.Fields().value(2).toInteger();
            }
            auto Reader = remote::MakeReader(server_);
            auto Found = Reader->Resolve(Location, Context).get();
            if (!Found.HasValue()) return Found.Failure();
            entry_ = Found.Value();
            if (entry_.directory_) return Error{ErrorCategory::InvalidRequest, "document-open-path"};
            auto Source = std::make_shared<ProviderContentSource>(Reader, entry_);
            Direct = Source;
            Fetch = [Source](qint64 At, int N, OperationContext C) { return remote::ReadRange(*Source, At, N, C); };
        } else {
            if (!prefix_.contains("remoteId") && !pipe_.isEmpty()) {
                auto Opened = OpenHosted(path_, Context);
                if (!Opened.HasValue()) return Opened.Failure();
                prefix_ = std::move(Opened.Value());
            }
            if (prefix_["remoteUri"] != path_ || prefix_["remoteId"].toString().size() != 32 || pipe_.isEmpty()
                || prefix_["length"].toInteger(-1) < 0) return Error{ErrorCategory::InvalidRequest, "view.source"};
            if (prefix_["reload"].toBool()) {
                auto Updated = plugins::CallImageArchive(pipe_, {{"op", "view.reload"}, {"id", prefix_["remoteId"]}, {"offset", 0}}, Context);
                if (!Updated.HasValue()) return Updated.Failure();
                prefix_["length"] = Updated.Value().json_["length"];
                prefix_["generation"] = Updated.Value().json_["generation"];
            }
            entry_.locator_ = Location;
            entry_.name_ = prefix_["name"].toString().toStdString();
            entry_.size_ = prefix_["length"].toInteger();
            Fetch = [Pipe = pipe_, Id = prefix_.value("remoteId").toString(), Generation = prefix_.value("generation").toInteger()](qint64 At, int N, OperationContext C) -> Result<QByteArray> {
                auto Result = plugins::CallImageArchive(Pipe, {{"op", "view.read"}, {"id", Id}, {"generation", Generation}, {"offset", At}, {"count", N}}, C);
                if (!Result.HasValue()) return Result.Failure();
                return std::move(Result.Value().bytes_);
            };
        }
        if (entry_.size_ > INT64_MAX) return Error{ErrorCategory::BudgetExceeded, "document-text-too-large"};
        const qint64 Size = qint64(entry_.size_);
        ranges_ = std::make_shared<remote::ViewRanges>(Size, std::move(Fetch));
        const auto Suffix = QFileInfo(display_).suffix().toLower();
        const auto Ext = Suffix.toStdString();
        const bool Package = IsWebDocumentFormat(Suffix) || Suffix == "epub";
        const auto Extensions = video::VideoExtensions(videoSettings_);
        QByteArray Header;
        if (Extensions.contains(Suffix) && (Suffix == "ts" || Suffix == "vob")) {
            auto Probe = ranges_->Read(0, int(qMin<qint64>(512, Size)), Context);
            if (!Probe.HasValue()) return Probe.Failure();
            Header = Probe.Value();
        }
        const bool Video = video::IsVideoDocument(Suffix, Header, Extensions);
        if (Video && Size > qint64(qBound(16, videoSettings_["materializeLimitMiB"].toInt(1024), 8192)) * 1024 * 1024)
            return Error{ErrorCategory::BudgetExceeded, "document-video-limit"};
        const bool Binary = Video || Package || Suffix == "pdf" || std::ranges::find(ImageDocumentExtensions, Ext) != ImageDocumentExtensions.end();
        if (server_.peer_ && Binary && !Package && !Video) {
            auto Page = Sheet(Suffix == "pdf", 0, Context);
            if (!Page.HasValue()) return Page.Failure();
            TextInput Output;
            Output.path_ = path_;
            Output.source_ = entry_;
            Output.sheet_ = std::make_shared<PeerSheet>(std::move(Page.Value()));
            Output.viewId_ = Output.sheet_->pdf_ ? "pdf" : "image";
            return Output;
        }
        if (Package && (!largeOnly_ || Size > 20000000) && !Confirmed) {
            Error Failure{ErrorCategory::InvalidRequest, "remote-download-confirmation"};
            Failure.userAction_ = std::to_string(Size);
            return Failure;
        }
        const auto &Limits = text::Scale::Current();
        const bool Preview = !server_.peer_ && Viewer && !Binary && Large.prefix_ && Size >= Limits.confirm_;
        paged_ = Viewer && !Binary && !Preview && Size > 8 * 1024 * 1024;
        if (server_.peer_ && paged_) {
            auto First = PeerPage(0, Encoding, Context);
            if (!First.HasValue()) return First.Failure();
            return std::move(First.Value().input_);
        }
        if (!Viewer && !Binary && Size >= Limits.confirm_ && !Confirmed) {
            Error Failure{ErrorCategory::InvalidRequest, "document-large-text-confirmation"};
            Failure.userAction_ = std::to_string(Size);
            return Failure;
        }
        if (!Viewer && !Binary && Size > Limits.maximum_) return Error{ErrorCategory::BudgetExceeded, "document-text-too-large"};
        auto Capture = [&](TextInput& Input) -> std::optional<Error> {
            if (Viewer || !server_.peer_ || Binary) return {};
            auto Hash = PeerCopy::Hash(server_, entry_, Context);
            if (!Hash.HasValue()) return Hash.Failure();
            if (Hash.Value() != Input.hash_) return Error{ErrorCategory::StaleRevision, "save.changed"};
            peerCopy_ = std::make_shared<PeerCopy>(PeerCopy{local_, Input.bytes_, Input.hash_});
            pendingCopy_.reset();
            return {};
        };
        if (Binary || (!Viewer && Size > 8 * 1024 * 1024)) {
            // Only native decoders receive a local path. Retain the private file
            // for helpers that reopen it and remove it with the document.
            auto Pattern = scratch::Session::Current().Template("remote") + "." + (Binary ? Suffix : QString("txt"));
            auto Temporary = std::make_shared<QTemporaryFile>(Pattern);
            if (!Temporary->open()) return Error{ErrorCategory::Unavailable, "document-backing-open"};
            auto Copy = ranges_->ReadAll(Direct.get(), [&](QByteArrayView Bytes) {
                return Temporary->write(Bytes.data(), Bytes.size()) == Bytes.size();
            }, Context);
            if (!Copy.HasValue()) return Copy.Failure();
            if (!Temporary->flush()) return Error{ErrorCategory::Unavailable, "document-scratch-space"};
            Temporary->close();
            auto Read = ReadDocumentFile(Temporary->fileName(), Context, Viewer, {}, {}, {}, {{"videoSettings", videoSettings_}}, false, Encoding, Large);
            if (!Read.HasValue()) return Read.Failure();
            local_ = std::move(Temporary);
            if (auto Failure = Capture(Read.Value())) return *Failure;
            Read.Value().source_ = entry_;
            if (!Package && !Video) Read.Value().path_ = path_;
            return Read;
        }
        TextInput Input;
        Input.path_ = path_;
        Input.source_ = entry_;
        const auto Count = Preview ? Limits.prefix_ : paged_ ? remote::ViewRanges::Block : Size;
        if (Count == Size) {
            Input.bytes_.reserve(Size);
            auto Copy = ranges_->ReadAll(Direct.get(), [&](QByteArrayView Bytes) {
                Input.bytes_.append(Bytes);
                return true;
            }, Context);
            if (!Copy.HasValue()) return Copy.Failure();
        } else {
            auto Bytes = ranges_->Read(0, int(Count), Context);
            if (!Bytes.HasValue()) return Bytes.Failure();
            Input.bytes_ = std::move(Bytes.Value());
        }
        if (Count < Size) {
            Input.prefixTotal_ = Size;
            if (auto Pos = Input.bytes_.lastIndexOf('\n'); Pos > Count / 2 && !Input.bytes_.contains('\0'))
                Input.bytes_.truncate(Pos + 1);
        }
        for (int Attempt = 0;; ++Attempt) {
            Input.hash_ = crypto::Sha256::Hash(Input.bytes_);
            auto Decoded = DecodeTextInput(Input, Encoding);
            if (Decoded.HasValue()) {
                if (auto Failure = Capture(Decoded.Value())) return *Failure;
                return Decoded;
            }
            if (Count == Size || Attempt == 3) return Decoded;
            Input.bytes_.chop(1);
        }
    }
}
