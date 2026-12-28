#include "documentHostBroker.hpp"
#include "archiveDraftDirectory.hpp"
#include "commonLibs/document/documentHostProtocol.hpp"
#include "commonLibs/storage/nativeNetworkPath.hpp"
#include "commonLibs/storage/progressReporting.hpp"
#include "../nativeFilePath.hpp"
#include "../scratchSession.hpp"
#include <QUuid>
#include <QFile>
#include <QSaveFile>
#include <QStorageInfo>
#include <QFileInfo>
#include <QDir>
#include <QJsonDocument>
#include <QDateTime>
#include <algorithm>
#include <qt_windows.h>
#include <fcntl.h>
#include <io.h>

namespace hc::document
{
    DocumentSaveFile::DocumentSaveFile(const QStringList& Folders)
    {
        for (const auto& Folder : Folders) {
            const auto Path = QDir(Folder).filePath(".hc-save-" + QUuid::createUuid().toString(QUuid::Id128));
            const auto Handle = CreateFileW(reinterpret_cast<LPCWSTR>(storage::native::FilePath(Path).utf16()), GENERIC_READ | GENERIC_WRITE | DELETE,
                FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, CREATE_NEW,
                FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
            if (Handle == INVALID_HANDLE_VALUE) continue;
            const int Descriptor = _open_osfhandle(reinterpret_cast<intptr_t>(Handle), _O_RDWR | _O_BINARY);
            if (Descriptor < 0) { CloseHandle(Handle); continue; }
            if (!file_.open(Descriptor, QIODevice::ReadWrite | QIODevice::Unbuffered, QFileDevice::AutoCloseHandle)) { _close(Descriptor); continue; }
            path_ = Path;
            return;
        }
    }
    bool DocumentSaveFile::Append(QByteArrayView Bytes)
    {
        if (!file_.isOpen() || file_.write(Bytes.data(), Bytes.size()) != Bytes.size()) return false;
        hash_.AddData(Bytes);
        size_ += Bytes.size();
        return true;
    }
    bool DocumentSaveFile::Read(const std::function<bool(QByteArrayView)>& Reader)
    {
        if (!file_.isOpen() || !file_.seek(0)) return false;
        hc::crypto::Sha256 Hash;
        QByteArray Buffer(qsizetype(std::min<qint64>(size_, 1024 * 1024)), Qt::Uninitialized);
        for (qint64 Done = 0; Done < size_;) {
            const auto Count = file_.read(Buffer.data(), std::min<qint64>(Buffer.size(), size_ - Done));
            if (Count <= 0) return false;
            Done += Count;
            const QByteArrayView Chunk(Buffer.constData(), Count);
            Hash.AddData(Chunk);
            // The caller publishes only after the last chunk: a damaged file must not reach that point.
            if (Done == size_ && Hash.Result() != Sha256()) return false;
            if (!Reader(Chunk)) return false;
        }
        return true;
    }
    std::optional<DocumentHostBroker::EditorInput> DocumentHostBroker::ResolveEditorInput(const QString& SourceToken) const
    {
        const auto At=sources_.find(SourceToken);if(At==sources_.end())return {};
        const auto& Binding=At->second;
        const auto Kind=Binding.source_.locator_.kind_;
        // 압축 파일의 루트는 항목 자체가 아니므로 편집기에는 항목을 풀어 놓은 사본만 건넨다.
        if(Binding.source_.locator_.nesting_.empty() && (Kind==storage::LocatorKind::Local||Kind==storage::LocatorKind::Smb))
            return EditorInput{QString::fromUtf8(Binding.source_.locator_.root_),true,{},{}};
        if(Binding.lease_)return EditorInput{QString::fromUtf8(Binding.lease_->LocalPath()),false,Binding.lease_,QString::fromUtf8(Binding.source_.name_)};
        return {};
    }
    QString DocumentHostBroker::Bind(storage::EntrySnapshot Source, std::shared_ptr<storage::IWritableStorage> Writer,
        std::shared_ptr<storage::IMaterializedFileLease> Lease, QByteArray ContentHash, storage::ProviderContentSource::ArchiveWriteback ArchiveWriteback)
    {
        if (!Source.id_.revision_ || Source.directory_) return {};
        const auto Token = QUuid::createUuid().toString(QUuid::Id128);
        sources_.emplace(Token, Binding{std::move(Source), std::move(Writer), std::move(Lease), std::move(ContentHash), std::move(ArchiveWriteback)}); return Token;
    }
    QJsonObject DocumentHostBroker::Commit(const QJsonObject& Prepared, storage::OperationContext Context)
    {
        const auto Encoded = Prepared["bytes"].toString().toLatin1();
        if (Encoded.size() > ((HostChunkLimit + 2) / 3) * 4) return {{"error", "document-inline-save-budget"}, {"committed", false}};
        const auto Bytes = QByteArray::fromBase64(Encoded, QByteArray::AbortOnBase64DecodingErrors);
        if (Bytes.toBase64() != Encoded) return {{"error", "document-save-payload"}, {"committed", false}};
        return CommitBytes(Prepared, Bytes, Context);
    }
    QJsonObject DocumentHostBroker::CommitBytes(const QJsonObject& Prepared, const QByteArray& Bytes, storage::OperationContext Context)
    {
        return commit(Prepared, {Bytes.size(), hc::crypto::Sha256::Hash(Bytes), [&](const DocumentWriteChunk& Write) {
            return Write(std::as_bytes(std::span(Bytes.constData(), std::size_t(Bytes.size()))));
        }}, std::move(Context));
    }
    QJsonObject DocumentHostBroker::CommitFile(const QJsonObject& Prepared, DocumentSaveFile& File, storage::OperationContext Context)
    {
        return commit(Prepared, {File.Size(), File.Sha256(), [&](const DocumentWriteChunk& Write) {
            return File.Read([&](QByteArrayView Chunk) { return Write(std::as_bytes(std::span(Chunk.data(), std::size_t(Chunk.size())))); });
        }}, std::move(Context));
    }
    std::unique_ptr<DocumentSaveFile> DocumentHostBroker::openSaveFile(const Binding& Target, qint64 Length) const
    {
        const auto Scratch = hc::scratch::Session::Current().Folder("document-save");
        QStringList Folders;
        if (Target.archiveWriteback_) {
            const auto Root = ArchiveDraftRoot();
            if (!Root.isEmpty() && QDir().mkpath(Root)) Folders << Root;
        }
        // On a share the received bytes would travel three times instead of once.
        else if (Target.source_.locator_.kind_ == storage::LocatorKind::Local && !storage::native::ServerLocation(Target.source_.locator_))
            Folders << QFileInfo(QString::fromUtf8(Target.source_.locator_.root_)).absolutePath();
        // The writer may have more rights in the destination folder than this process.
        Folders << Scratch;
        // The writer stages its own copy beside the destination, so that volume needs room for both.
        // Folders without the room are the last resort: the free space may be wrong or change.
        const auto Volume = [](const QString& Folder) { return QStorageInfo(Folder).rootPath(); };
        const auto Destination = Volume(Folders.front());
        std::stable_partition(Folders.begin(), Folders.end(), [&](const QString& Folder) {
            const auto Free = freeSpace_ ? freeSpace_(Folder) : QStorageInfo(Folder).bytesAvailable();
            return Free < 0 || Free / (Volume(Folder) == Destination ? 2 : 1) >= Length;
        });
        auto File = std::make_unique<DocumentSaveFile>(Folders);
        return File->IsOpen() ? std::move(File) : nullptr;
    }
    QJsonObject DocumentHostBroker::CommitStream(const QJsonObject& Prepared, const SaveReader& Read, storage::OperationContext Context, qint64 InMemoryLimit)
    {
        const auto Fail = [&](const QString& Code, storage::ErrorCategory Category) {
            return QJsonObject{{"action", "commitSave"}, {"documentId", Prepared["documentId"]}, {"saveToken", Prepared["saveToken"]},
                {"revision", Prepared["revision"]}, {"committed", false}, {"error", Code}, {"errorCategory", int(Category)}};
        };
        bool Valid = false;
        const auto Length = Prepared["byteLength"].toString().toLongLong(&Valid);
        if (!Valid || Length < 0) return Fail("document-save-stream-length", storage::ErrorCategory::BudgetExceeded);
        QByteArray Bytes;
        std::unique_ptr<DocumentSaveFile> File;
        if (Length > InMemoryLimit) {
            const auto At = sources_.find(Prepared["sourceToken"].toString());
            if (At == sources_.end()) return Fail("document-stale-source-or-save-token", storage::ErrorCategory::Unavailable);
            File = openSaveFile(At->second, Length);
            if (!File) return Fail("document-save-stream-file", storage::ErrorCategory::Unavailable);
        } else Bytes.reserve(qsizetype(Length));
        for (qint64 Done = 0; Done < Length;) {
            if (const auto Stop = Context.Check({"document"})) return Fail(QString::fromStdString(Stop->code_), Stop->category_);
            const auto Chunk = Read(Done, int(HostChunkLimit));
            if (!Chunk.HasValue()) return Fail(QString::fromStdString(Chunk.Failure().code_), Chunk.Failure().category_);
            const auto Encoded = Chunk.Value()["bytes"].toString().toLatin1();
            if (Encoded.size() > ((HostChunkLimit + 2) / 3) * 4) return Fail("document-save-stream-chunk", storage::ErrorCategory::BudgetExceeded);
            const auto Decoded = QByteArray::fromBase64(Encoded, QByteArray::AbortOnBase64DecodingErrors);
            if (Decoded.isEmpty() || Decoded.toBase64() != Encoded || Decoded.size() > Length - Done
                || Chunk.Value()["offset"].toString() != QString::number(Done)
                || Chunk.Value()["eof"].toBool() != (Done + Decoded.size() == Length))
                return Fail("document-save-stream-corrupt", storage::ErrorCategory::InvalidRequest);
            if (!File) Bytes += Decoded;
            else if (!File->Append(Decoded)) return Fail("document-save-stream-file", storage::ErrorCategory::Unavailable);
            Done += Decoded.size();
            Context.Advance();
        }
        return File ? CommitFile(Prepared, *File, std::move(Context)) : CommitBytes(Prepared, Bytes, std::move(Context));
    }
    QJsonObject DocumentHostBroker::commit(const QJsonObject& Prepared, const Content& Data, storage::OperationContext Context)
    {
        QJsonObject Reply{{"action", "commitSave"}, {"documentId", Prepared["documentId"]},
            {"saveToken", Prepared["saveToken"]}, {"revision", Prepared["revision"]}, {"committed", false}};
        auto Fail = [&](const QString& Code, storage::ErrorCategory Category = storage::ErrorCategory::Unavailable) { Reply["error"] = Code; Reply["errorCategory"] = int(Category); return Reply; };
        const auto Token = Prepared["sourceToken"].toString(), SaveToken = Prepared["saveToken"].toString();
        auto At = sources_.find(Token);
        if (At == sources_.end() || (!At->second.writer_ && !At->second.archiveWriteback_) || SaveToken.size() != 32 || retiredSaves_.contains(SaveToken)) return Fail("document-stale-source-or-save-token");
        if (retiredSaves_.size() >= 4096) return Fail("p0-save-token-budget");
        auto& Binding = At->second;
        if (Prepared.contains("byteLength") && Prepared["byteLength"].toString() != QString::number(Data.size_)) return Fail("document-save-length");
        if (Prepared.contains("sha256") && Prepared["sha256"].toString().toLatin1() != Data.sha256_.toHex()) return Fail("document-save-checksum");
        // Replay is rejected even after an unsuccessful attempt. A retry captures
        // a fresh immutable revision and obtains a new save token in the helper.
        retiredSaves_.insert(SaveToken);
        if (Binding.archiveWriteback_) {
            if (!Binding.draft_) {
                // The edited copy is the user's only one until the archive is updated: keep it with the
                // other recovery copies (owner.lock tells a live session from one whose process ended).
                Binding.draft_ = std::make_shared<ArchiveDraftDirectory>(ArchiveDraftRoot());
                if (!Binding.draft_->isValid()) return Fail("archive-draft-directory");
                if (!QDir(Binding.draft_->path()).mkdir("content")) return Fail("archive-draft-directory");
                Binding.draftPath_ = Binding.draft_->filePath("content/" + QFileInfo(QString::fromUtf8(Binding.source_.name_)).fileName());
                Binding.archiveHash_ = Binding.hash_;
                if (Binding.archiveHash_.isEmpty() && Binding.lease_) {
                    QFile Original(QString::fromStdString(Binding.lease_->LocalPath()));
                    hc::crypto::Sha256 Hash;
                    if (!Original.open(QIODevice::ReadOnly) || !Hash.AddData(&Original)) { Binding.draft_.reset(); return Fail("archive-draft-baseline"); }
                    Binding.archiveHash_ = Hash.Result();
                }
            }
            QSaveFile Draft(Binding.draftPath_);
            std::optional<storage::Error> Stopped;
            const auto Write = [&](std::span<const std::byte> Chunk) {
                if ((Stopped = Context.Check({"document"}))) return false;
                if (Draft.write(reinterpret_cast<const char*>(Chunk.data()), qint64(Chunk.size())) != qint64(Chunk.size())) return false;
                Context.Advance();
                return true;
            };
            const bool Written = Draft.open(QIODevice::WriteOnly) && Data.write_(Write);
            if (Stopped) return Fail(QString::fromStdString(Stopped->code_), Stopped->category_);
            if (!Written || !Draft.commit()) return Fail("archive-draft-save");
            Binding.archivePending_ = Data.sha256_ != Binding.archiveHash_;
            // A failed update or helper crash must not delete the user's only edited copy.
            Binding.draft_->setAutoRemove(!Binding.archivePending_);
            const auto& Locator = Binding.source_.locator_;
            WriteArchiveDraftManifest(Binding.draft_->path(), QJsonObject{{"schemaVersion", 2},
                {"purpose", "archive-preview-edit"}, {"createdUtc", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}, {"owner", Token}, {"retention", "until-recovered-or-explicitly-discarded"}, {"source", QString::fromStdString(storage::Serialize(Locator))},
                {"name", QFileInfo(Binding.draftPath_).fileName()}, {"archivePath", Locator.kind_ == storage::LocatorKind::Archive ? QString::fromUtf8(Locator.root_) : QString{}},
                {"entryPath", Locator.nesting_.empty() ? QString{} : QString::fromUtf8(Locator.nesting_.back().entry_)}, {"nesting", int(Locator.nesting_.size())},
                {"baselineSha256", QString::fromLatin1(Binding.archiveHash_.toHex())}, {"draft", Binding.draftPath_}, {"pending", Binding.archivePending_}});
            Reply["committed"] = true; Reply["archivePending"] = Binding.archivePending_; Reply["draftPath"] = Binding.draftPath_;
            return Reply;
        }
        storage::Result<storage::WriteReceipt> Saved = storage::Error{storage::ErrorCategory::Internal, "document-save"};
        const storage::DestinationExpectation Expected{true, Binding.source_.id_.revision_};
        if ((Binding.source_.locator_.kind_ == storage::LocatorKind::Local || Binding.source_.locator_.kind_ == storage::LocatorKind::Smb) && !Binding.hash_.isEmpty())
        {
            QFile Current(QString::fromUtf8(Binding.source_.locator_.root_));
            if (!Current.open(QIODevice::ReadOnly)) return Fail("document-source-read");
            // 열고 나서 읽기 전용으로 바뀐 원본도 임시 파일 교체로 덮어쓰지 않는다.
            BY_HANDLE_FILE_INFORMATION Info{};
            const auto Handle = reinterpret_cast<HANDLE>(_get_osfhandle(Current.handle()));
            if (GetFileInformationByHandle(Handle, &Info) && (Info.dwFileAttributes & FILE_ATTRIBUTE_READONLY))
                return Fail("document-read-only", storage::ErrorCategory::AccessDenied);
            hc::crypto::Sha256 Hash;
            while (!Current.atEnd()) {
                if (auto Stop = Context.Check({"document"})) return Fail(QString::fromStdString(Stop->code_), Stop->category_);
                const auto Chunk = Current.read(256 * 1024);
                if (Chunk.isEmpty() && !Current.atEnd()) return Fail("document-source-read");
                Hash.AddData(Chunk);
                Context.Advance();
            }
            if (Current.error() != QFileDevice::NoError) return Fail("document-source-read");
            if (Hash.Result() != Binding.hash_) return Fail("document-external-content-change", storage::ErrorCategory::StaleRevision);
        }
        {
            Saved = SaveDocumentStream(*Binding.writer_, Binding.source_.locator_, Expected, std::uint64_t(Data.size_), Data.write_,
                storage::AdvanceOnProgress(Context));
            if (!Saved.HasValue()) return Fail(QString::fromStdString(Saved.Failure().code_), Saved.Failure().category_);
            auto Fresh = Binding.writer_->Inspect(Binding.source_.locator_, {});
            if (Fresh.HasValue() && Fresh.Value()) Binding.source_ = *Fresh.Value();
            else { Binding.source_.id_.revision_.reset(); Saved.Value().cleanupErrors_.push_back({storage::ErrorCategory::Unavailable, "document-post-commit-inspect"}); }
        }
        Binding.hash_ = Data.sha256_;
        Reply["committed"] = Saved.Value().destinationCommitted_;
        Reply["cleanupWarning"] = !Saved.Value().cleanupErrors_.empty(); return Reply;
    }
    void DocumentHostBroker::CaptureLoadedHash(const QString& Token, const QByteArray& Hash)
    {
        const auto At = sources_.find(Token);
        if (At != sources_.end() && At->second.hash_.isEmpty() && Hash.size() == 32) At->second.hash_ = Hash;
    }
    QJsonObject DocumentHostBroker::CommitArchive(const QString& Token, bool Discard, storage::OperationContext Context)
    {
        const auto At = sources_.find(Token);
        if (At == sources_.end()) return {{"error", "archive-source-expired"}};
        auto& Binding = At->second;
        if (!Binding.archivePending_) return {{"committed", true}};
        if (!Discard) {
            const auto Saved = Binding.archiveWriteback_(Binding.draftPath_.toStdString(), Context);
            if (!Saved.HasValue()) return {{"error", QString::fromStdString(Saved.Failure().code_)}, {"draftPath", Binding.draftPath_}};
        }
        Binding.archivePending_ = false;
        Binding.draft_->setAutoRemove(true);
        return {{"committed", true}};
    }
    void DocumentHostBroker::Retain(const std::set<QString>& Tokens) { std::erase_if(sources_, [&](const auto& Item) { return !Tokens.contains(Item.first); }); }
    void DocumentHostBroker::Close() { sources_.clear(); retiredSaves_.clear(); }
}
