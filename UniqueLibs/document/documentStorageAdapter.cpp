#include "documentStorageAdapter.hpp"
#include "UniqueLibs/video/videoFormats.hpp"
#include "commonLibs/document/epub/epubPackage.hpp"
#include "commonLibs/document/documentFormatSupport.hpp"
#include "UniqueLibs/document/sqlite/sqliteFormat.hpp"
#include "imagePerformance.hpp"
#include "imageDecodeCache.hpp"
#include "imageComposite.hpp"
#include "imagePartialDecoder.hpp"
#include "imageResolution.hpp"
#include "commonLibs/document/documentHostProtocol.hpp"
#include "imageBook.hpp"
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "UniqueLibs/nativeStorageRevision.hpp"
#include "UniqueLibs/nativeFilePath.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "../../commonLibs/Qt/sha256.hpp"
#include <QFile>
#include <QFileInfo>
#include <QTemporaryFile>
#include "UniqueLibs/scratchSession.hpp"
#include <QDir>
#include <QStringConverter>
#include "documentTextCodec.hpp"
#include "text/TextDocumentLoader.h"
#include "text/TextScale.h"
#include <QBuffer>
#include <QStorageInfo>
#include <QCoreApplication>
#include <QThreadPool>
#include <QImageReader>

namespace hc::document
{
    using namespace storage;
    namespace
    {
        Error Invalid(const char* Code) { return {ErrorCategory::InvalidRequest, Code, {"document"}}; }
        Locator nativeLocation(const QString& Path) {
            auto Native=QDir::toNativeSeparators(Path);
            if(Native.startsWith("\\\\?\\UNC\\",Qt::CaseInsensitive))Native="\\\\"+Native.mid(8);
            else if(Native.startsWith("\\\\?\\"))Native=Native.mid(4);
            return {Native.startsWith("\\\\")?LocatorKind::Smb:LocatorKind::Local,Native.toUtf8().toStdString()};
        }
        void documentReadRevision(EntrySnapshot& Source,const QString& Path)
        {
            auto Native=QDir::toNativeSeparators(Path);
            if(Native.startsWith("\\\\?\\UNC\\",Qt::CaseInsensitive))Native="\\\\"+Native.mid(8);
            // RDP IDs change across handles even when the file is unchanged.
            // Preserve exact mtime/size checks; document saves additionally verify
            // the original SHA-256 before beginning the write transaction.
            if(Native.startsWith("\\\\tsclient\\",Qt::CaseInsensitive)&&Source.id_.revision_)
                Source.id_.revision_=native::MetadataRevision(*Source.id_.revision_);
        }
        Result<QByteArray> Read(QFile& File, OperationContext Context, bool Image = false, hc::crypto::Sha256* Digest = nullptr, QByteArray* Revision = nullptr, qint64 Limit = DocumentByteLimit, const std::function<void(QImage)>& Preview = {}, const std::function<void(QString)>& TextPreview = {}, const QByteArray& Prefix = {}, QSize PreviewBounds = {1024, 1024}, QIODevice* Backing = nullptr, const std::function<void(const QByteArray&)>& Sink = {})
        {
            const auto Path=File.fileName();
            ImageTraceSpan ReadTrace("file.read-and-hash",Path);
            if (auto Stop = Context.Check({"document"})) return *Stop;
            if (!File.isOpen() && !File.open(QIODevice::ReadOnly)) return Error{ErrorCategory::AccessDenied, "document-open-denied"};
            if (File.pos()!=0 && !File.seek(0))return Invalid("document-probe-seek");
            const auto FileSize=File.size();
            if (!Image && FileSize > Limit) return Error{ErrorCategory::BudgetExceeded, "p0-text-byte-limit"};
            const auto Before=Revision?ImageDecodeCache::Signature(File):QByteArray{};
            ImagePartialDecoder Progressive(PreviewBounds);
            QByteArray Bytes;
            if(!Backing && FileSize>=0&&FileSize<=64*1024*1024)Bytes.reserve(FileSize);
            const auto Append = [&](const QByteArray& Chunk) {
                if (Sink) Sink(Chunk);
                if (Backing) return Backing->write(Chunk) == Chunk.size();
                Bytes += Chunk;
                return true;
            };
            if (!Prefix.isEmpty()) {
                if (Prefix.size() > FileSize || !File.seek(Prefix.size())) return Invalid("document-prefix-range");
                if (!Append(Prefix)) return Error{ErrorCategory::Unavailable,"document-backing-write"};
                if (Digest) Digest->AddData(Prefix);
            }
            const auto PublishText = [&](const QByteArray& Available) {
                if (!TextPreview || Available.isEmpty()) return;
                const auto Sample = Available.first(std::min<qsizetype>(Available.size(), 64 * 1024));
                const auto Encoding = Sample.startsWith("\xff\xfe") ? QStringDecoder::Utf16LE
                    : Sample.startsWith("\xfe\xff") ? QStringDecoder::Utf16BE : QStringDecoder::Utf8;
                QStringDecoder Decoder(Encoding); QString Text = Decoder(Sample);
                if (Decoder.hasError() || Text.contains(QChar::Null)) return;
                Text = Text.left(32768);
                if (!Text.isEmpty() && Text.back().isHighSurrogate()) Text.chop(1);
                TextPreview(Text);
            };
            if (!Prefix.isEmpty() && File.atEnd()) PublishText(Prefix);
            bool TextPublished = false;
            while(!File.atEnd()) { if(auto Stop=Context.Check({"document"}))return *Stop;auto Chunk=File.read(256*1024);if(Chunk.isEmpty()&&!File.atEnd())return Error{ErrorCategory::Unavailable,"document-read-incomplete"};ReadTrace.AddBytes(Chunk.size());if(Context.reportProgress_)Context.reportProgress_({std::uint64_t(File.pos()),0,0,std::uint64_t(FileSize),Path.toStdString()});if(Digest)Digest->AddData(Chunk);if(!Append(Chunk))return Error{ErrorCategory::Unavailable,"document-backing-write"};Context.Advance();
                if (TextPreview && !TextPublished) {
                    TextPublished = true;
                    PublishText(Backing ? (Prefix.isEmpty() ? Chunk : Prefix) : Bytes);
                }
                if (!File.atEnd()) Progressive.Update(Bytes, Preview);
                if(!Image && File.pos()>Limit)return Error{ErrorCategory::BudgetExceeded,"document-read-budget"}; }
            if (File.error() != QFileDevice::NoError || (!Image && File.pos() > Limit) || !File.atEnd())
                return Error{ErrorCategory::Unavailable, "document-read-incomplete"};
            if(Revision){const auto After=ImageDecodeCache::Signature(File);if(!Before.isEmpty()&&Before!=After)return Error{ErrorCategory::StaleRevision,"document-changed-during-read"};*Revision=After;}
            return Bytes;
        }

        // Fills the editor document while the file is read once, so the window thread never copies the text.
        class DocumentFiller {
        public:
            DocumentFiller(qint64 Size, const QString& Encoding, bool LongLines)
                : longLines_(LongLines), utf8_(Encoding.isEmpty() || CanonicalEncodingName(Encoding) == "UTF-8")
            {
                if (utf8_) document_ = std::make_shared<hc::text::TextDocumentLoader>(Size);
            }
            // Raw bytes of the file. Stops as soon as they turn out not to be UTF-8 text.
            void AddFile(const QByteArray& Chunk)
            {
                if (!utf8_) return;
                pending_ += Chunk;
                if (!started_) {
                    if (pending_.size() < 3 && !Chunk.isEmpty()) return;
                    started_ = true;
                    if (pending_.startsWith("\xff\xfe") || pending_.startsWith("\xfe\xff")) return reject();
                    if (pending_.startsWith("\xef\xbb\xbf")) pending_.remove(0, 3);
                }
                const auto Ready = pending_.first(completeLength(pending_));
                if (Ready.contains('\0') || !Ready.isValidUtf8()) return reject();
                AddText(Ready);
                pending_.remove(0, Ready.size());
            }
            void AddText(const QByteArray& Utf8)
            {
                for (const unsigned char Byte : Utf8) utf16Count_ += ((Byte & 0xc0) != 0x80) + (Byte >= 0xf0);
                size_ += Utf8.size();
                longest_.Add(std::string_view(Utf8.constData(), std::size_t(Utf8.size())));
                // The parts need the whole text; this document would only cost memory.
                if (needsParts()) document_.reset();
                if (document_ && !document_->Append(std::string_view(Utf8.constData(), std::size_t(Utf8.size())))) failed_ = true;
                if (document_ && document_->Lines() > hc::text::Scale::Current().lines_) { tooManyLines_ = true; document_.reset(); }
            }
            bool IsUtf8() const { return utf8_ && pending_.isEmpty(); }
            qint64 Utf16Count() const { return utf16Count_; }
            qint64 Size() const { return size_; }
            Result<TextInput> Attach(TextInput Input, const OperationContext& Context)
            {
                if (tooManyLines_) return Error{ErrorCategory::BudgetExceeded, "document-too-many-lines", {"document"}};
                Input.longestLine_ = longest_.Length();
                if (needsParts()) {
                    Input.parts_ = std::make_shared<hc::text::LineParts>();
                    document_ = hc::text::TextDocumentLoader::LoadParts(std::string_view(Input.utf8_.constData(), std::size_t(Input.utf8_.size())),
                        *Input.parts_, [&] { Context.Advance(); return Context.Check({"document"}).has_value(); });
                    if (auto Stop = Context.Check({"document"})) return *Stop;
                } else if (document_) {
                    document_->Finish();
                }
                if (failed_ || !document_) return Error{ErrorCategory::Unavailable, "document-memory"};
                Input.loaded_ = std::move(document_);
                return Input;
            }
        private:
            // Everything except a character that continues in the next chunk.
            static qsizetype completeLength(const QByteArray& Bytes)
            {
                const auto Size = Bytes.size();
                for (qsizetype Back = 1; Back <= qMin<qsizetype>(3, Size); ++Back) {
                    const auto Byte = static_cast<unsigned char>(Bytes[Size - Back]);
                    if ((Byte & 0xc0) == 0x80) continue;
                    const qsizetype Needed = Byte >= 0xf0 ? 4 : Byte >= 0xe0 ? 3 : Byte >= 0xc0 ? 2 : 1;
                    return Needed > Back ? Size - Back : Size;
                }
                return Size;
            }
            bool needsParts() const
            {
                const auto& Limits = hc::text::Scale::Current();
                return longest_.Length() > (longLines_ ? Limits.editableLine_ : Limits.longLine_);
            }
            void reject() { utf8_ = false; document_.reset(); pending_.clear(); }

            const bool longLines_;
            bool utf8_, started_ = false, failed_ = false, tooManyLines_ = false;
            QByteArray pending_;
            qint64 utf16Count_ = 0, size_ = 0;
            hc::text::LongestLine longest_;
            std::shared_ptr<hc::text::TextDocumentLoader> document_;
        };

        // Bytes cut at an arbitrary place, without the character that the cut left incomplete. Other encodings stay as they are.
        QByteArray wholeUtf8(const QByteArray& Bytes)
        {
            for (qsizetype Cut = 0; Cut < qMin<qsizetype>(4, Bytes.size()); ++Cut)
                if (const auto Whole = Bytes.chopped(Cut); Whole.isValidUtf8()) return Whole;
            return Bytes;
        }

        // Refuses a text before any temporary file is written: above the supported size, or without room for the
        // copy, the editor buffer and the recovery baseline.
        std::optional<Error> refuseLargeText(quint64 Size, const QByteArray& Sample, const QString& Encoding)
        {
            const auto Refuse = [](ErrorCategory Category, const char* Code, qint64 Needed, qint64 Available) {
                auto Failure = Error{Category, Code, {"document"}};
                Failure.userAction_ = std::to_string(Needed) + "/" + std::to_string(Available);
                return Failure;
            };
            const auto Maximum = hc::text::Scale::Current().maximum_;
            if (Size > quint64(Maximum)) return Refuse(ErrorCategory::BudgetExceeded, "document-text-too-large", qint64(Size), Maximum);
            const auto Whole = wholeUtf8(Sample);
            const bool Utf8 = Encoding.isEmpty() ? Whole.isValidUtf8() && !Whole.contains('\0') : CanonicalEncodingName(Encoding) == "UTF-8";
            const auto Needed = qint64(double(Size) * (Utf8 ? 2.5 : 4.3));
            const QStorageInfo Volume(hc::scratch::Session::Current().IsValid() ? hc::scratch::Session::Current().Path() : QDir::tempPath());
            const auto Given = hc::text::Scale::Current().scratchFree_;
            const auto Available = Given >= 0 ? Given : Volume.isValid() ? Volume.bytesAvailable() : -1;
            if (Available >= 0 && Available < Needed) return Refuse(ErrorCategory::Unavailable, "document-scratch-space", Needed, Available);
            return {};
        }

        // The beginning of a large text, cut at a line where possible.
        Result<TextInput> readPrefix(TextInput Input, QFile& File, const QString& Encoding, const OperationContext& Context)
        {
            if (auto Stop = Context.Check({"document"})) return *Stop;
            if (!File.isOpen() || !File.seek(0)) return Error{ErrorCategory::AccessDenied, "document-open-denied"};
            Input.prefixTotal_ = File.size();
            Input.bytes_ = File.read(hc::text::Scale::Current().prefix_);
            if (File.error() != QFileDevice::NoError || Input.bytes_.isEmpty()) return Error{ErrorCategory::Unavailable, "document-read-incomplete"};
            const bool Wide = Input.bytes_.startsWith("\xff\xfe") || Input.bytes_.startsWith("\xfe\xff") || CanonicalEncodingName(Encoding).startsWith("UTF-16");
            if (const auto Line = Input.bytes_.lastIndexOf('\n'); !Wide && Line > Input.bytes_.size() / 2) Input.bytes_.truncate(Line + 1);
            else if (!Wide) Input.bytes_ = wholeUtf8(Input.bytes_);
            Input.hash_ = hc::crypto::Sha256::Hash(Input.bytes_);
            auto Decoded = DecodeTextInput(Input, Encoding);
            // The cut may also fall inside a character of another encoding.
            for (int Cut = 0; !Decoded.HasValue() && Cut < 3 && Input.bytes_.size() > 1; ++Cut) {
                Input.bytes_.chop(1);
                Decoded = DecodeTextInput(Input, Encoding);
            }
            return Decoded;
        }

        struct TextFileMapping {
            std::shared_ptr<QTemporaryFile> file_;
            uchar* data_ = nullptr;
            qint64 size_ = 0;

            explicit TextFileMapping(std::shared_ptr<QTemporaryFile> Backing) : file_(std::move(Backing))
            {
                size_ = file_->size();
                if (size_ > 0 && file_->flush())
                    data_ = file_->map(0, size_);
            }
            ~TextFileMapping()
            {
                auto Close = [File = std::move(file_), Data = data_]() mutable { if (Data) File->unmap(Data); File.reset(); };
                // Deleting several GiB takes over a second, and the last owner is usually the window thread.
                if (size_ >= 64 * 1024 * 1024 && qApp && !QCoreApplication::closingDown()) QThreadPool::globalInstance()->start(std::move(Close));
                else Close();
            }
        };

        Result<TextInput> mappedUtf8(TextInput Input, const std::shared_ptr<TextFileMapping>& Mapping,
            const QString& Encoding, DocumentFiller& Filler, const OperationContext& Context)
        {
            if (!Mapping->data_) return Error{ErrorCategory::Unavailable, "document-backing-map"};
            const auto Raw = QByteArray::fromRawData(reinterpret_cast<const char*>(Mapping->data_), Mapping->size_);
            Input.bom_ = Raw.startsWith("\xef\xbb\xbf");
            const auto Bytes = Input.bom_ ? QByteArray::fromRawData(Raw.constData() + 3, Raw.size() - 3) : Raw;
            // The filler checked exactly these bytes while they were copied.
            if (Filler.Size() != Bytes.size()) return Error{ErrorCategory::Unavailable, "document-backing-incomplete"};
            Input.utf16Count_ = Filler.Utf16Count();
            Input.detection_ = !Encoding.isEmpty() ? TextDetection::Explicit : Input.bom_ ? TextDetection::Bom
                : Input.utf16Count_ == Bytes.size() ? TextDetection::AsciiOnly : TextDetection::Utf8Strict;
            Input.utf8_ = Bytes;
            Input.textSnapshot_ = TextSnapshot::FromBacking(Mapping,
                std::string_view(Bytes.constData(), static_cast<std::size_t>(Bytes.size())), Input.bom_ ? "\xef\xbb\xbf" : "");
            Input.eol_ = QLatin1String(Input.textSnapshot_->LineEndingName("LF"));
            return Filler.Attach(std::move(Input), Context);
        }

        Result<TextInput> mappedLegacyText(TextInput Input, const std::shared_ptr<TextFileMapping>& Original,
            const QString& Override, OperationContext Context, bool LongLines)
        {
            if (!Original->data_) return Error{ErrorCategory::Unavailable, "document-backing-map"};
            const auto Raw = QByteArray::fromRawData(reinterpret_cast<const char*>(Original->data_), Original->size_);
            const bool Auto = Override.isEmpty();
            const auto Encoding = Auto
                ? (Raw.startsWith("\xff\xfe") ? QStringLiteral("UTF-16LE") :
                    Raw.startsWith("\xfe\xff") ? QStringLiteral("UTF-16BE") : QStringLiteral("CP949"))
                : CanonicalEncodingName(Override);
            if (Encoding.isEmpty()) return Invalid("document-encoding-unavailable");
            if (Encoding == "UTF-8" || (Auto && Raw.startsWith("\xef\xbb\xbf"))) {
                if (Raw.contains('\0')) return Invalid("document-text-nul-or-surrogate");
                return Invalid("document-decode-invalid");
            }
            const bool Wide = Encoding == "UTF-16LE" || Encoding == "UTF-16BE";
            const bool Bom = (Encoding == "UTF-16LE" && Raw.startsWith("\xff\xfe")) ||
                (Encoding == "UTF-16BE" && Raw.startsWith("\xfe\xff"));
            if (Wide && Raw.size() % 2) return Invalid("document-decode-truncated-utf16");
            const auto Guard = Encoding == "UTF-16LE" ? QByteArray("X\0", 2)
                : Encoding == "UTF-16BE" ? QByteArray("\0X", 2) : QByteArray("X");
            auto Decoded = std::make_shared<QTemporaryFile>(hc::scratch::Session::Current().Template("text-utf8"));
            if (!Decoded->open()) return Error{ErrorCategory::Unavailable,"document-backing-open"};
            std::vector<TextSnapshot::BackedSegment> Segments;
            Input.utf16Count_ = 0;
            DocumentFiller Filler(Raw.size() + Raw.size() / 2, "UTF-8", LongLines);
            constexpr qsizetype SegmentSize = 64 * 1024;
            for (qsizetype Offset = Bom ? 2 : 0; Offset < Raw.size();) {
                if (auto Stop = Context.Check({"document"})) return *Stop;
                const auto Remaining = Raw.size() - Offset;
                auto Count = std::min(Remaining, SegmentSize);
                const auto Decode = [&](qsizetype Length) {
                    QByteArray Block = Guard;
                    Block.append(Raw.constData() + Offset, Length);
                    return DecodeDocumentText(Block, Encoding);
                };
                auto Part = Decode(Count);
                // A character can span the end of the current window. Retrying
                // up to three trailing bytes preserves CRLF and scalar boundaries.
                if (Count != Remaining) {
                    const auto OriginalCount = Count;
                    while (!Part.HasValue() && OriginalCount - Count < 3) Part = Decode(--Count);
                }
                if (!Part.HasValue()) return Part.Failure();
                const auto Text = QStringView(Part.Value().text_).sliced(1);
                const auto Utf8 = Text.toUtf8();
                if (Decoded->write(Utf8) != Utf8.size()) return Error{ErrorCategory::Unavailable,"document-backing-write"};
                Filler.AddText(Utf8);
                Context.Advance();
                Input.utf16Count_ += Text.size();
                Segments.push_back({static_cast<std::size_t>(Utf8.size()),
                    std::string_view(Raw.constData() + Offset, static_cast<std::size_t>(Count))});
                Offset += Count;
            }
            auto Owner = std::make_shared<TextFileMapping>(Decoded);
            if (!Owner->data_) return Error{ErrorCategory::Unavailable,"document-backing-map"};
            Input.encoding_ = Encoding;
            Input.bom_ = Bom;
            Input.detection_ = !Auto ? TextDetection::Explicit : Bom ? TextDetection::Bom : TextDetection::Cp949Fallback;
            Input.utf8_ = QByteArray::fromRawData(reinterpret_cast<const char*>(Owner->data_), Owner->size_);
            const auto Encode = [Encoding](std::string_view Utf8) {
                const auto Result = EncodeDocumentText(QString::fromUtf8(Utf8.data(), Utf8.size()), Encoding, false);
                return Result.HasValue() ? TextSnapshot::EncodingResult{Result.Value().toStdString(), {}}
                    : TextSnapshot::EncodingResult{{}, Result.Failure().code_};
            };
            Input.textSnapshot_ = TextSnapshot::FromBackedSegments(std::make_shared<decltype(std::pair(Original, Owner))>(Original, Owner),
                std::string_view(Input.utf8_.constData(), static_cast<std::size_t>(Input.utf8_.size())), Segments, Encode,
                Bom ? std::string(Raw.constData(), 2) : std::string{});
            Input.eol_ = QLatin1String(Input.textSnapshot_->LineEndingName("LF"));
            return Filler.Attach(std::move(Input), Context);
        }
    }
    Result<TextInput> ReadDocumentFile(const QString& Path, OperationContext Context, bool Unlimited, std::function<void(QImage)> Preview, QSize PreviewBounds, std::function<void(QString)> TextPreview, QJsonObject ReadPrefix, bool DeferOriginal, const QString& Encoding, LargeTextOptions Large)
    {
        ImageTraceSpan Trace("document.read",Path);
        if(PreviewBounds.isEmpty())PreviewBounds=QSize(1024,1024);
        PreviewBounds=PreviewBounds.boundedTo(QSize(4096,4096));
        const QFileInfo FileInfo(Path);
        if(!FileInfo.isAbsolute())return Invalid("document-absolute-path-required");
        if(IsImageBook(Path)||FileInfo.isDir()) {
            auto Book=OpenImageBook(Path,Context,false,Preview,PreviewBounds);if(!Book.HasValue())return Book.Failure();
            if(auto Stop=Context.Check({"image-book"}))return *Stop;
            TextInput Input;Input.path_=QFileInfo(Path).absoluteFilePath();Input.viewId_="image";Input.book_=Book.Value();
            // Books are read-only page sources. A content hash of the complete
            // archive must not force an SMB download before its first page.
            Input.hash_=hc::crypto::Sha256::Hash((Input.path_+Book.Value()->revision_).toUtf8());
            return Input;
        }
        const auto Canonical=FileInfo.canonicalFilePath();if(Canonical.isEmpty())return Error{ErrorCategory::NotFound,"document-file-missing"};
        const auto Location=nativeLocation(Canonical);auto Reader=MakeNativeReadProvider(Location.kind_);
        auto Before=Reader->Resolve(Location,Context.Bounded()).get();if(!Before.HasValue())return Before.Failure();
        documentReadRevision(Before.Value(),Canonical);
        const auto Suffix = QFileInfo(Path).suffix().toLower();
        const auto Video = ReadPrefix["videoSettings"].toObject();
        const auto Extensions = hc::video::VideoExtensions(Video);
        if (Extensions.contains(Suffix)) {
            QByteArray Header;
            if (Suffix == "ts" || Suffix == "vob") {
                QFile File(Canonical);
                if (!File.open(QIODevice::ReadOnly)) return Error{ErrorCategory::AccessDenied, "document-open-denied"};
                Header = File.read(512);
            }
            if (hc::video::IsVideoDocument(Suffix, Header, Extensions)) {
                TextInput Input;
                Input.path_ = Canonical;
                Input.source_ = Before.Value();
                Input.viewId_ = "video";
                // 읽기 전용 슬롯의 식별자다. 저장 검증용 내용 해시로 쓰지 않는다.
                Input.hash_ = hc::crypto::Sha256::Hash((Canonical + QString::number(FileInfo.size()) + '/'
                    + QString::number(FileInfo.lastModified().toMSecsSinceEpoch())).toUtf8());
                return Input;
            }
        }
        if (hc::document::IsWebDocumentFormat(Suffix)) {
            if (!Unlimited && Before.Value().size_ > DocumentByteLimit) return Error{ErrorCategory::BudgetExceeded,"p0-text-byte-limit"};
            TextInput Input; Input.path_ = Canonical; Input.source_ = Before.Value(); Input.viewId_ = Suffix;
            return Input;
        }
        // SQLite 데이터베이스(설계 261113 3절): 내용은 sqlite3 가 파일을 직접 연다. 바이트를 읽지 않고 경로만 넘긴다.
        // SQLite 확장자는 머리로 확인해 아니면 실패로(텍스트로 넘기지 않는다 — Thumbs.db 같은 OLE 파일), 문서 확장자가 아닌
        // 파일은 머리가 평문 SQLite 일 때만 SQLite 로 연다.
        {
            const auto Suffix=QFileInfo(Canonical).suffix().toLower().toStdString();
            const bool SqliteSuffix=std::find(SqliteDocumentExtensions.begin(),SqliteDocumentExtensions.end(),Suffix)!=SqliteDocumentExtensions.end();
            const bool KnownSuffix=std::find(DocumentExtensions.begin(),DocumentExtensions.end(),Suffix)!=DocumentExtensions.end();
            if(SqliteSuffix||(!KnownSuffix&&hc::sqlite::HeaderSniffing())){
                const auto Header=hc::sqlite::InspectFile(Canonical);
                const bool Sqlite=SqliteSuffix?(Header.kind_!=hc::sqlite::FileKind::NotSqlite&&Header.kind_!=hc::sqlite::FileKind::Unreadable):Header.kind_==hc::sqlite::FileKind::Plain;
                if(Sqlite){
                    if(auto Stop=Context.Check({"document"}))return *Stop;
                    const QFileInfo Info(Canonical);
                    TextInput Input;Input.path_=Canonical;Input.source_=Before.Value();Input.viewId_="sqlite";
                    Input.hash_=hc::crypto::Sha256::Hash((Canonical+QString::number(Info.size())+QLatin1Char('/')
                        +QString::number(Info.lastModified().toMSecsSinceEpoch())).toUtf8());
                    return Input;
                }
                if(SqliteSuffix&&Header.kind_==hc::sqlite::FileKind::NotSqlite)return Invalid("document-sqlite-not-database");
            }
        }
        auto Cached=ImageDecodeCache::JoinPrefetch(Canonical,Context.stopToken_,Context.Bounded().deadline_,Preview);
        if(const auto Stop=Context.Check({"document"}))return *Stop;
        if(Cached){
            auto After=Reader->Stat(Before.Value().id_,Context.Bounded()).get();if(!After.HasValue())return After.Failure();
            documentReadRevision(After.Value(),Canonical);
            if(auto Stop=Context.Check({"document"}))return *Stop;
            TextInput Input;Input.path_=Canonical;Input.source_=After.Value();Input.bytes_=Cached->bytes_;Input.hash_=Cached->hash_;Input.image_=Cached->image_;Input.viewId_="image";
            if(Cached->originalSize_.isValid()){
                if(DeferOriginal)Input.deferredOriginalSize_=Cached->originalSize_;
                else {
                    if (Preview) Preview(Input.image_);
                    if (auto Stop=Context.Check({"document"})) return *Stop;
                    Input.image_=DecodeCapturedOriginal(Input.bytes_,Cached->originalSize_);
                    if(Input.image_.isNull())return Invalid("document-image-incomplete");
                    if(auto Stop=Context.Check({"document"}))return *Stop;
                    ImageDecodeCache::Remember(Canonical,{Input.bytes_,Input.hash_,Cached->signature_,Input.image_});
                }
            }
            return Input;
        }
        QFile ProbeFile(Canonical);
        const bool ProbeOpen = ProbeFile.open(QIODevice::ReadOnly);
        QByteArray Prefix;
        // A probe belongs to one immutable provider revision. Never reuse bytes
        // after replacement or for an extracted file with a different identity.
        const auto Encoded = ReadPrefix["bytes"].toString().toLatin1();
        const auto PrefixId = storage::ParseResourceId(ReadPrefix["sourceId"].toString().toStdString());
        const auto PrefixLocation = storage::ParseLocator(ReadPrefix["sourceLocator"].toString().toStdString());
        auto Captured = Before.Value().id_;
        if (PrefixId.HasValue()) Captured.revision_ = PrefixId.Value().revision_;
        // Native IDs include a reader-session prefix. Transfer the version to
        // this reader's identity only after checking the exact native location.
        const bool SamePath = PrefixLocation.HasValue() && PrefixLocation.Value().kind_ == Before.Value().locator_.kind_
            && PrefixLocation.Value().nesting_.empty()
            && QDir::cleanPath(QDir::fromNativeSeparators(QString::fromStdString(PrefixLocation.Value().root_))).compare(
                QDir::cleanPath(QDir::fromNativeSeparators(Canonical)), Qt::CaseInsensitive) == 0;
        if (ProbeOpen && Encoded.size() <= 87384 && SamePath && PrefixId.HasValue() && Captured.revision_
            && PrefixId.Value().providerId_ == Before.Value().id_.providerId_ && Reader->Stat(Captured, Context.Bounded()).get().HasValue()) {
            auto Decoded = QByteArray::fromBase64Encoding(Encoded, QByteArray::AbortOnBase64DecodingErrors);
            if (Decoded && Decoded.decoded.size() <= 65536 && quint64(Decoded.decoded.size()) <= Before.Value().size_) Prefix = std::move(Decoded.decoded);
        }
        bool ImageContent = false, PdfContent = false;
        // The host may already have read this revision's header during startup.
        // Formats requiring bytes beyond the captured prefix retry on the file.
        // Small text candidates fit in one read. The final buffer still goes
        // through PDF and image detection, including renamed binary files.
        const bool SmallText = Before.Value().size_ <= 65536 && (Suffix == "txt" || Suffix == "md" || Suffix == "markdown");
        if (!SmallText && !Prefix.isEmpty()) {
            QBuffer Buffer(&Prefix); Buffer.open(QIODevice::ReadOnly);
            QImageReader Probe(&Buffer); Probe.setDecideFormatFromContent(true);
            const auto Format = Probe.format();
            ImageContent = (Format == "jpeg" || Format == "png") && Probe.canRead()
                && DocumentImageFormatMatches(Format.toStdString(), Suffix.toStdString());
        }
        if (!SmallText && !ImageContent && ProbeOpen) {
            ImageTraceSpan ProbeTrace("image.probe",Path);
            const auto Header = ProbeFile.peek(5);
            PdfContent = Header == "%PDF-" && !hc::document::IsWebDocumentFormat(Suffix);
            QImageReader Probe(&ProbeFile); Probe.setDecideFormatFromContent(true);
            ImageContent = Probe.canRead() && DocumentImageFormatMatches(Probe.format().toStdString(), QFileInfo(Path).suffix().toLower().toStdString());
            if(ImageContent&&Header.size()>=2&&Header[0]=='P'&&Header[1]>='1'&&Header[1]<='6')ImageContent=!Probe.size().isEmpty();
        }
        if (QStringList{"pdf", "hwp", "hwpx", "docx", "xlsx", "pptx", "epub"}.contains(QFileInfo(Path).suffix().toLower())) TextPreview = {};
        hc::crypto::Sha256 Digest;QByteArray Revision;
        // Metadata-only sources have no reliable per-handle identity to cache;
        // their exact version is rechecked by Stat and their bytes by SHA-256.
        const bool HasIdentity=Before.Value().id_.revision_&&Before.Value().id_.revision_->token_.find(":identity:")!=std::string::npos;
        const bool Epub = Suffix == "epub";
        std::shared_ptr<QTemporaryFile> Backing;
        const bool TextContent = !ImageContent && !PdfContent && Suffix != "pdf" && !IsWebDocumentFormat(Suffix) && !Epub;
        const bool LargeText = TextContent && Before.Value().size_ >= quint64(hc::text::Scale::Current().confirm_);
        if (LargeText && Large.prefix_) {
            TextInput Input; Input.path_ = Canonical; Input.source_ = Before.Value();
            return readPrefix(std::move(Input), ProbeFile, Encoding, Context);
        }
        if (LargeText) {
            if (auto Refused = refuseLargeText(Before.Value().size_, ProbeOpen && ProbeFile.seek(0) ? ProbeFile.peek(64 * 1024) : QByteArray{}, Encoding))
                return *Refused;
        }
        if (LargeText && Large.confirm_) {
            auto Request = Error{ErrorCategory::InvalidRequest,"document-large-text-confirmation"};
            Request.userAction_ = std::to_string(Before.Value().size_);
            return Request;
        }
        if ((PdfContent || TextContent) && !Epub && Before.Value().size_ >= 8 * 1024 * 1024) {
            Backing = std::make_shared<QTemporaryFile>(hc::scratch::Session::Current().Template(PdfContent ? "pdf-source" : "text-source"));
            if (!Backing->open()) return Error{ErrorCategory::Unavailable,"document-backing-open"};
        }
        std::optional<DocumentFiller> Filler;
        if (Backing && TextContent) Filler.emplace(qint64(Before.Value().size_), Encoding, Large.longLines_);
        const auto Fill = [&](const QByteArray& Chunk) { Filler->AddFile(Chunk); };
        auto Bytes=Read(ProbeFile,Context,(ImageContent||PdfContent||TextContent||Unlimited)&&!Epub,&Digest,HasIdentity?&Revision:nullptr,Epub?epub::InputLimit:DocumentByteLimit,ImageContent?Preview:std::function<void(QImage)>{}, ImageContent||PdfContent?std::function<void(QString)>{}:TextPreview,Prefix,PreviewBounds,Backing.get(),Filler?std::function<void(const QByteArray&)>(Fill):std::function<void(const QByteArray&)>{});
        if(!Bytes.HasValue()) {
            if(Epub&&Bytes.Failure().category_==ErrorCategory::BudgetExceeded)return Error{ErrorCategory::BudgetExceeded,"epub-input-budget"};
            return Bytes.Failure();
        }
        auto After=Reader->Stat(Before.Value().id_,Context.Bounded()).get();if(!After.HasValue())return After.Failure();
        documentReadRevision(After.Value(),Canonical);
        TextInput Input;Input.path_=Canonical;Input.source_=After.Value();Input.bytes_=std::move(Bytes.Value());
        Input.hash_=Digest.Result();
        if (Backing) {
            if (Backing->size() != qint64(Before.Value().size_) || !Backing->flush())
                return Error{ErrorCategory::Unavailable,"document-backing-incomplete"};
            if (PdfContent) {
                Backing->close();
                Input.pdfBacking_ = std::move(Backing);
                Input.viewId_ = "pdf";
                return Input;
            }

            auto Mapping = std::make_shared<TextFileMapping>(Backing);
            if (Filler->IsUtf8()) return mappedUtf8(std::move(Input), Mapping, Encoding, *Filler, Context);
            Filler.reset();
            return mappedLegacyText(std::move(Input), Mapping, Encoding, Context, Large.longLines_);
        }
        // RHWP validates the container and renders in its isolated process.
        // Never decode an HWPX ZIP or binary HWP as text or an image book.
        if(Suffix=="epub"){Input.viewId_="epub";return Input;}
        if(Input.bytes_.startsWith("%PDF-")) {Input.viewId_="pdf";return Input;}
        if(Suffix=="pdf")return Invalid("document-pdf-invalid-header");
        Input.image_=ImageDecodeCache::FindDecoded(Canonical,Input.hash_);
        if(!Input.image_.isNull()){
            ImageDecodeCache::Remember(Canonical,{Input.bytes_,Input.hash_,Revision,Input.image_});Input.viewId_="image";return Input;
        }
        QBuffer Buffer(&Input.bytes_);Buffer.open(QIODevice::ReadOnly);QImageReader ImageReader(&Buffer);
        if(ImageReader.canRead() && DocumentImageFormatMatches(ImageReader.format().toStdString(), Suffix.toStdString())) {
            const auto Size=ImageReader.size();
            // The PBM plugin recognizes a plain-text line beginning with P4.
            // An invalid image header must fall through to TEXT; explicit image
            // suffixes are still rejected by the codec check below.
            if(!Size.isEmpty()) {
                // Qt and the OS report allocation failure; image dimensions are not a product quota.
                QImageReader::setAllocationLimit(0);
                const bool Jpeg = Input.bytes_.startsWith(QByteArray("\xff\xd8", 2));
                qsizetype BrokenScan = -1;
                if (Jpeg && !HasCompleteJpeg(Input.bytes_, &BrokenScan)) {
                    // Only a display request can accept provisional pixels.
                    if (!DeferOriginal) return Invalid("document-image-incomplete");
                    ImageReader.setAutoTransform(true);
                    Input.image_ = ImagePartialDecoder::RecoverJpeg(Input.bytes_, BrokenScan);
                    if (Input.image_.isNull()) Input.image_ = ImageReader.read();
                    if (auto Stop = Context.Check({"document"})) return *Stop;
                    if (Input.image_.isNull()) return Invalid("document-image-incomplete");
                    Input.partialImage_ = true;
                    Input.viewId_ = "image";
                    return Input;
                }
                bool PreviewPublished=false;
                if(Preview || DeferOriginal) {
                    ImageReader.setAutoTransform(true);
                    const auto Detailed = PreviewBounds * DisplayDecodeReserve;
                    if (Preview)
                        if (auto Quick = ImagePartialDecoder::DecodeQuickPreview(Input.bytes_, PreviewBounds, Detailed); !Quick.isNull()) Preview(std::move(Quick));
                    auto Scaled = ImagePartialDecoder::DecodeCompletePreview(Input.bytes_, Detailed,
                        DeferOriginal ? &Input.deferredOriginalSize_ : nullptr);
                    if (!Scaled.isNull()) {
                        if (Preview) { Preview(Scaled); PreviewPublished = true; }
                        if (Input.deferredOriginalSize_.isValid() && Input.deferredOriginalSize_ != Scaled.size()) {

                            Input.image_ = std::move(Scaled);
                            if (auto Stop = Context.Check({"document"})) return *Stop;
                            ImageDecodeCache::Remember(Canonical, {Input.bytes_, Input.hash_, Revision,
                                Input.image_, Input.deferredOriginalSize_});
                            Input.viewId_ = "image";
                            return Input;
                        }
                        Input.deferredOriginalSize_ = {};
                    }
                }
                if(auto Stop=Context.Check({"document"}))return *Stop;
                ImageReader.setAutoTransform(true);{ImageTraceSpan DecodeTrace("image.decode",Path);Input.image_=ImageReader.read();}
                if(Input.image_.isNull()){
                    if(Preview){auto Partial=ImagePartialDecoder::Decode(Input.bytes_);if(!Partial.isNull())Preview(std::move(Partial));}
                    if (const auto* Code = PhotoshopCompositeError(Input.bytes_)) return Invalid(Code);
                    return Invalid("document-image-incomplete");
                }
                if(auto Stop=Context.Check({"document"}))return *Stop;
                // The native scaled decode already supplied presentation pixels.
                // Keep the original for editing without resizing it a second time.
                if(Preview&&!PreviewPublished)Preview(Input.image_.width()>PreviewBounds.width() || Input.image_.height()>PreviewBounds.height()
                    ? Input.image_.scaled(PreviewBounds,Qt::KeepAspectRatio,Qt::SmoothTransformation) : Input.image_);
                if(auto Stop=Context.Check({"document"}))return *Stop;
                ImageDecodeCache::Remember(Canonical,{Input.bytes_,Input.hash_,Revision,Input.image_});
                Input.viewId_="image";return Input;
            }
        }
        if (const auto* Code = PhotoshopCompositeError(Input.bytes_)) return Invalid(Code);
        if(IsImageFile(Path)||QStringList{"heic","heif","avif","jxl"}.contains(Suffix)){
            if(Preview){auto Partial=ImagePartialDecoder::Decode(Input.bytes_);if(!Partial.isNull())Preview(std::move(Partial));}
            return Invalid("document-image-codec-unavailable-or-corrupt");
        }

        return DecodeTextInput(std::move(Input), Encoding);
    }
    Result<TextInput> DecodeTextInput(TextInput Input, const QString& Encoding)
    {
        auto Text=DecodeDocumentText(Input.bytes_,Encoding);if(!Text.HasValue())return Text.Failure();
        Input.text_=Text.Value().text_;Input.encoding_=Text.Value().encoding_;Input.bom_=Text.Value().bom_;Input.detection_=Text.Value().detection_;
        Input.utf8_ = Input.encoding_ == "UTF-8" ? (Input.bom_ ? Input.bytes_.mid(3) : Input.bytes_) : Input.text_.toUtf8();
        Input.textSnapshot_ = MakeDocumentTextSnapshot(Input.utf8_.toStdString(), Input.encoding_, Input.bom_);
        Input.eol_ = QLatin1String(Input.textSnapshot_->LineEndingName("LF"));
        return Input;
    }
    Result<TextInput> ReadTextFile(const QString& Path, OperationContext Context)
    {
        if (!QFileInfo(Path).isAbsolute()) return Invalid("document-absolute-path-required");
        const auto Canonical = QFileInfo(Path).canonicalFilePath();
        if (Canonical.isEmpty()) return Error{ErrorCategory::NotFound, "document-file-missing"};
        const auto Location=nativeLocation(Canonical);auto Reader = MakeNativeReadProvider(Location.kind_);
        auto Before = Reader->Resolve(Location, Context).get(); if (!Before.HasValue()) return Before.Failure();
        documentReadRevision(Before.Value(),Canonical);
        QFile File(Canonical);
        auto ReadResult = Read(File, Context); if (!ReadResult.HasValue()) return ReadResult.Failure();
        auto After = Reader->Stat(Before.Value().id_, Context).get(); if (!After.HasValue()) return After.Failure();
        documentReadRevision(After.Value(),Canonical);
        auto Bytes = std::move(ReadResult.Value());
        TextInput Input; Input.path_ = Canonical; Input.source_ = After.Value();
        Input.hash_ = hc::crypto::Sha256::Hash(Bytes);
        Input.bom_ = Bytes.startsWith("\xef\xbb\xbf");
        if (Input.bom_) Bytes.remove(0, 3);
        QStringDecoder Decoder(QStringDecoder::Utf8); Input.text_ = Decoder(Bytes);
        if (Decoder.hasError() || Input.text_.contains(QChar::Null)) return Invalid("p0-utf8-text-required");
        // Qt uses U+2029 for structural blocks, so a literal separator cannot
        // round-trip in this P1 view. Reject it instead of rewriting the source.
        if (Input.text_.contains(QChar(0x2029))) return Invalid("p1-paragraph-eol-unavailable");
        const auto CrLf = Input.text_.count("\r\n");
        auto Other = Input.text_; Other.remove("\r\n");
        if (Other.contains('\r') || (CrLf && Other.contains('\n'))) return Invalid("p0-mixed-eol-unavailable");
        Input.eol_ = CrLf ? "CRLF" : "LF";
        Input.text_.replace("\r\n", "\n"); return Input;
    }
    QByteArray EncodeText(const QString& Text, bool Bom, const QString& Eol)
    {
        auto Output = Text; Output.replace("\r\n", "\n");
        if (Eol == "CRLF") Output.replace("\n", "\r\n");
        return (Bom ? QByteArray("\xef\xbb\xbf") : QByteArray{}) + Output.toUtf8();
    }
    static Result<LocalSaveResult> saveFrom(const QString& Path, std::uint64_t Size, const DocumentWriteSource& Source,
        DestinationExpectation Expected, const QByteArray& ExpectedHash, OperationContext Context, bool InspectOverwrite)
    {
        if (!QFileInfo(Path).isAbsolute()) return Invalid("p0-save-target-or-budget");
        const auto Location=nativeLocation(Path);
        auto Reader = MakeNativeReadProvider(Location.kind_);
        std::shared_ptr<void> OverwritePin;
        if (InspectOverwrite && QFileInfo::exists(Path)) {
            // Hold the inspected bytes stable through publication. The transaction
            // moves the old file to its backup and needs delete sharing.
            const auto File = CreateFileW(native::FilePath(Path).toStdWString().c_str(), GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (File == INVALID_HANDLE_VALUE) return Error{ErrorCategory::Unavailable, "win32:" + std::to_string(GetLastError())};
            OverwritePin = std::shared_ptr<void>(File, [](void* Handle) { CloseHandle(Handle); });
            auto Existing = Reader->Resolve(Location, Context.Bounded()).get();
            if (!Existing.HasValue()) return Existing.Failure();
            if (Existing.Value().directory_ || (Existing.Value().attributes_ & FILE_ATTRIBUTE_REPARSE_POINT))
                return Invalid("document-save-target-invalid");
            documentReadRevision(Existing.Value(), Path);
            Expected = {true, Existing.Value().id_.revision_};
        }
        if (!OverwritePin && Expected.exists_ && !ExpectedHash.isEmpty())
        {
            QFile Current(Path); if (!Current.open(QIODevice::ReadOnly)) return Error{ErrorCategory::AccessDenied, "document-open-denied"};
            hc::crypto::Sha256 Hash;
            while (!Current.atEnd()) {
                if (auto Stop = Context.Check({"document"})) return *Stop;
                const auto Chunk = Current.read(256 * 1024);
                if (Chunk.isEmpty() && !Current.atEnd()) return Error{ErrorCategory::Unavailable, "document-read-incomplete"};
                Hash.AddData(Chunk);
                Context.Advance();
            }
            if (Current.error() != QFileDevice::NoError) return Error{ErrorCategory::Unavailable, "document-read-incomplete"};
            if (Hash.Result() != ExpectedHash)
                return Error{ErrorCategory::StaleRevision, "document-external-content-change"};
        }
        auto Writer = MakeNativeWritableStorage(Location.kind_, Reader);
        // The write session already hashes and verifies these exact bytes.
        std::string OutputHash;
        auto Saved = SaveDocumentStream(*Writer, Location, Expected, Size, Source, Context, &OutputHash);
        if (!Saved.HasValue()) return Saved.Failure();
        // A successful commit remains successful even if the post-commit query fails.
        auto Fresh = Reader->Resolve(Location, Context.Bounded()).get();
        LocalSaveResult Result; Result.receipt_ = std::move(Saved.Value());
        Result.hash_ = QByteArray::fromHex(QByteArray::fromStdString(OutputHash));
        if (Fresh.HasValue()) {documentReadRevision(Fresh.Value(),Path);Result.source_ = std::move(Fresh.Value());}
        else Result.receipt_.cleanupErrors_.push_back(Fresh.Failure());
        return Result;
    }
    Result<LocalSaveResult> SaveTextFile(const QString& Path, const QByteArray& Bytes,
        DestinationExpectation Expected, const QByteArray& ExpectedHash, OperationContext Context,
        bool Image, bool Unlimited, bool InspectOverwrite)
    {
        if (!Unlimited && !Image && Bytes.size() > DocumentByteLimit) return Invalid("p0-save-target-or-budget");
        return saveFrom(Path, Bytes.size(), [&](const DocumentWriteChunk& Write) {
            return Write(std::as_bytes(std::span(Bytes.constData(), std::size_t(Bytes.size()))));
        }, std::move(Expected), ExpectedHash, std::move(Context), InspectOverwrite);
    }

    Result<LocalSaveResult> SaveTextFile(const QString& Path, const TextSnapshot& Snapshot,
        DestinationExpectation Expected, const QByteArray& ExpectedHash, OperationContext Context, bool InspectOverwrite)
    {
        if (const auto Failure = Snapshot.SerializationError(); !Failure.empty()) return Invalid(Failure.c_str());
        return saveFrom(Path, Snapshot.SerializedSize(), [&](const DocumentWriteChunk& Write) {
            return Snapshot.ForEachSerialized([&](std::string_view Bytes) {
                return Write(std::as_bytes(std::span(Bytes.data(), Bytes.size())));
            });
        }, std::move(Expected), ExpectedHash, std::move(Context), InspectOverwrite);
    }
}
