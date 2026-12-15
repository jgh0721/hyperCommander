#include "stdafx.h"
#include "extract.hpp"

/// 모듈
#include "contentSniff.hpp"
#include "extractWorker.hpp"
#include "legacyOffice.hpp"

/// 고유 라이브러리
#include "UniqueLibs/document/documentTextCodec.hpp"

/// 공통 라이브러리
#include "commonLibs/document/epub/epubArchive.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QJsonArray>
#include <QElapsedTimer>
#include <QScopeGuard>
#include <QXmlStreamReader>
#include <QtEndian>
#include <QtCore/qt_windows.h>
// Qt 키트가 내보내는 zlib(Qt6::ZlibPrivate).
#include <zlib.h>
#include <fpdfview.h>
#include <fpdf_text.h>
#include <algorithm>
#include <iterator>
#include <memory>
#include <vector>

namespace hc::index
{
    namespace
    {
        constexpr DWORD TimeoutMs = 5000;
        // 1회성 자식의 출력 구역: UTF-16 MaxExtractChars 단위.
        constexpr DWORD MaxOutputBytes = content::MaxExtractChars * sizeof(char16_t);

        struct Handle {
            HANDLE value_ = nullptr;
            ~Handle() { if (value_) CloseHandle(value_); }
            Handle(const Handle&) = delete;
            Handle() = default;
        };
    }

    bool DocumentFormat(const QString& Extension)
    {
        static constexpr QStringView Formats[]{
            u"docx", u"xlsx", u"pptx", u"hwpx", u"hwp", u"doc", u"xls", u"ppt", u"pdf", u"epub", u"fb2"
        };
        return std::find(std::begin(Formats), std::end(Formats), Extension) != std::end(Formats);
    }

    int RunExtract(quintptr Section, quint32 InputSize, const QString& Extension)
    {
        using namespace content;
        const auto Format = FormatFromExtension(Extension);
        if (!Section || !InputSize || InputSize > MaxExtractInput || Format == ExtractFormat::None || quint32(Format) >= quint32(ExtractFormat::TestCrash))
            return 2;
        const auto Data = static_cast<char*>(MapViewOfFile(reinterpret_cast<HANDLE>(Section), FILE_MAP_READ | FILE_MAP_WRITE,
            0, 0, sizeof(DWORD) + size_t(InputSize) + MaxOutputBytes));
        if (!Data) return 3;
        const auto Unmap = qScopeGuard([&] { UnmapViewOfFile(Data); });
        const auto Result = ExtractInProcess(QByteArrayView(Data + sizeof(DWORD), InputSize), Format, MaxExtractChars);
        // 실패와 빈 본문은 v1과 같이 4. 잘림은 앞부분을 돌려준다(v1은 상한을 넘으면 빈 결과였다).
        if (!Result.Ok() || Result.text_.isEmpty()) return 4;
        const DWORD Length = DWORD(Result.text_.size());
        memcpy(Data + sizeof(DWORD) + InputSize, Result.text_.utf16(), size_t(Length) * sizeof(char16_t));
        memcpy(Data, &Length, sizeof(Length));
        return 0;
    }

    QString ExtractDocument(const QString& Extension, const QByteArray& Bytes, const std::atomic_bool& Stop, quint64* ChildCpu100ns)
    {
        if (ChildCpu100ns) *ChildCpu100ns = 0;
        if (Stop || !DocumentFormat(Extension) || Bytes.isEmpty() || Bytes.size() > qsizetype(content::MaxExtractInput)) return {};
        SECURITY_ATTRIBUTES Inherit{sizeof(Inherit), nullptr, TRUE};
        Handle Mapping;
        Mapping.value_ = CreateFileMappingW(INVALID_HANDLE_VALUE, &Inherit, PAGE_READWRITE, 0, DWORD(sizeof(DWORD) + Bytes.size() + MaxOutputBytes), nullptr);
        if (!Mapping.value_) return {};
        const auto Data = static_cast<char*>(MapViewOfFile(Mapping.value_, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, 0));
        if (!Data) return {};
        const auto Unmap = qScopeGuard([&] { UnmapViewOfFile(Data); });
        memcpy(Data + sizeof(DWORD), Bytes.constData(), Bytes.size());

        content::detail::SandboxChild Child;
        QString Error;
        const HANDLE Handles[]{Mapping.value_};
        const auto Arguments = QStringLiteral("extract --section %1 --bytes %2 --format %3").arg(quintptr(Mapping.value_)).arg(Bytes.size()).arg(Extension);
        if (!content::detail::StartSandboxed(Arguments, Handles, false, Child, Error)) {
            qWarning() << "extract-start" << Error;
            return {};
        }
        QElapsedTimer Time;
        Time.start();
        while (WaitForSingleObject(Child.process_, 30) == WAIT_TIMEOUT) {
            if (Stop || Time.elapsed() >= TimeoutMs) {
                Child.Terminate();
                return {};
            }
        }
        if (ChildCpu100ns) *ChildCpu100ns = Child.JobCpu100ns();
        DWORD Code = 1, Length = 0;
        if (!GetExitCodeProcess(Child.process_, &Code) || Code) return {};
        memcpy(&Length, Data, sizeof(Length));
        if (Length > content::MaxExtractChars) return {};
        // 자식은 신뢰하지 않는다: 길이를 확인했고, 내용도 다시 정리한다.
        return content::SanitizeExtractedText(QStringView(reinterpret_cast<const char16_t*>(Data + sizeof(DWORD) + Bytes.size()), Length));
    }
}

namespace hc::index::content
{
    namespace
    {
        quint16 U16(QByteArrayView Bytes, quint64 At) { return qFromLittleEndian<quint16>(Bytes.data() + At); }
        quint32 U32(QByteArrayView Bytes, quint64 At) { return qFromLittleEndian<quint32>(Bytes.data() + At); }

        // ZIP 기반 문서 한 개의 압축 해제 총량. 압축 폭탄을 시간 제한보다 먼저 끊는다(넘으면 거기까지를 "잘림"으로 낸다).
        constexpr quint64 ZipInflateBudget = 256ull << 20;
        // 중앙 디렉터리 항목 수 상한(UniqueLibs/document/hwpInputInspection.cpp의 Office 상한과 같다).
        constexpr quint32 MaxZipEntries = 16384;
        // deflate가 낼 수 있는 최대 압축률은 약 1032:1이다. 선언한 크기가 그보다 크면 거짓 머리다.
        constexpr quint64 MaxDeflateRatio = 1032;

        bool Whitespace(char16_t Unit) { return Unit == u' ' || Unit == u'\t' || Unit == u'\n'; }

        struct ZipEntry
        {
            QString name_;
            quint32 local_ = 0, compressed_ = 0, size_ = 0;
            quint16 flags_ = 0, method_ = 0;
        };

        ExtractFailure ReadZipDirectory(QByteArrayView Bytes, std::vector<ZipEntry>& Entries, quint64& DirectoryStart, QString& Reason)
        {
            Reason = QStringLiteral("zip-eocd");
            if (Bytes.size() < 22) return ExtractFailure::Corrupt;
            qsizetype End = -1;
            for (qsizetype At = Bytes.size() - 22; At >= std::max<qsizetype>(0, Bytes.size() - 22 - 0xFFFF); --At) {
                if (U32(Bytes, At) == 0x06054b50 && At + 22 + U16(Bytes, At + 20) <= Bytes.size()) {
                    End = At;
                    break;
                }
            }
            if (End < 0) return ExtractFailure::Corrupt;
            if (U16(Bytes, End + 4) || U16(Bytes, End + 6)) {
                Reason = QStringLiteral("zip-multidisk");
                return ExtractFailure::Unsupported;
            }
            const quint32 Count = U16(Bytes, End + 10);
            const quint64 Size = U32(Bytes, End + 12), Offset = U32(Bytes, End + 16);
            if (Count == 0xFFFF || Size == 0xFFFFFFFFu || Offset == 0xFFFFFFFFu) {
                Reason = QStringLiteral("zip64");
                return ExtractFailure::Unsupported;
            }
            if (Count > MaxZipEntries) {
                Reason = QStringLiteral("zip-entry-count");
                return ExtractFailure::TooLarge;
            }
            if (Offset + Size > quint64(End)) {
                Reason = QStringLiteral("zip-directory-range");
                return ExtractFailure::Corrupt;
            }
            DirectoryStart = Offset;
            const quint64 Limit = Offset + Size;
            quint64 At = Offset;
            Entries.clear();
            Entries.reserve(Count);
            for (quint32 I = 0; I < Count; ++I) {
                if (At + 46 > Limit || U32(Bytes, At) != 0x02014b50) {
                    Reason = QStringLiteral("zip-directory-entry");
                    return ExtractFailure::Corrupt;
                }
                const quint64 NameLength = U16(Bytes, At + 28);
                const quint64 Next = At + 46 + NameLength + U16(Bytes, At + 30) + U16(Bytes, At + 32);
                if (Next > Limit) {
                    Reason = QStringLiteral("zip-directory-entry");
                    return ExtractFailure::Corrupt;
                }
                ZipEntry Entry;
                Entry.flags_ = U16(Bytes, At + 8);
                Entry.method_ = U16(Bytes, At + 10);
                Entry.compressed_ = U32(Bytes, At + 20);
                Entry.size_ = U32(Bytes, At + 24);
                Entry.local_ = U32(Bytes, At + 42);
                Entry.name_ = QString::fromUtf8(Bytes.sliced(qsizetype(At + 46), qsizetype(NameLength)));
                Entries.push_back(std::move(Entry));
                At = Next;
            }
            Reason.clear();
            return ExtractFailure::None;
        }

        // 파일 이름 끝의 번호(slide12.xml → 12). 번호가 없으면 -1.
        qint64 TrailingNumber(QStringView Name)
        {
            auto Stem = Name;
            if (const auto Dot = Stem.lastIndexOf(u'.'); Dot > 0) Stem = Stem.first(Dot);
            qsizetype Start = Stem.size();
            while (Start > 0 && Stem[Start - 1].isDigit()) --Start;
            bool Ok = false;
            const auto Value = Stem.sliced(Start).toLongLong(&Ok);
            return Ok ? Value : -1;
        }

        // 본문 XML 하나를 흘려 읽는다: <t> 안의 글자만, p·si·c 끝에서 줄바꿈(v1 XmlBody와 같은 규칙).
        class XmlText
        {
        public:
            explicit XmlText(TextSink& Sink) : sink_(Sink) {}

            enum class State : quint8 { More, Done, Error, Dtd };

            State Feed(QByteArrayView Chunk)
            {
                xml_.addData(Chunk.toByteArray());
                for (;;) {
                    const auto Token = xml_.readNext();
                    switch (Token) {
                    case QXmlStreamReader::Invalid:
                        return xml_.error() == QXmlStreamReader::PrematureEndOfDocumentError ? State::More : State::Error;
                    case QXmlStreamReader::EndDocument:
                        return State::Done;
                    case QXmlStreamReader::DTD:
                        return State::Dtd;
                    case QXmlStreamReader::StartElement:
                        if (xml_.name() == u"t") ++text_;
                        break;
                    case QXmlStreamReader::EndElement: {
                        const auto Name = xml_.name();
                        if (Name == u"t" && text_) --text_;
                        else if (Name == u"p" || Name == u"si" || Name == u"c") sink_.LineBreak();
                        break;
                    }
                    case QXmlStreamReader::Characters:
                        if (text_) sink_.Append(xml_.text());
                        break;
                    default:
                        break;
                    }
                    if (sink_.Full()) return State::Done;
                }
            }

        private:
            QXmlStreamReader xml_;
            TextSink& sink_;
            int text_ = 0;
        };

        ExtractFailure ZipXmlText(QByteArrayView Bytes, ExtractFormat Format, TextSink& Sink, QString& Reason)
        {
            // 암호를 건 Office 문서는 ZIP이 아니라 EncryptedPackage 스트림을 담은 CFB다([MS-OFFCRYPTO]).
            if (Bytes.startsWith(QByteArrayView("\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1", 8))) {
                CompoundFile File;
                QString Ignored;
                if (File.Open(Bytes, Ignored) == ExtractFailure::None && File.Exists(u"EncryptedPackage")) {
                    Reason = QStringLiteral("ooxml-encrypted");
                    return ExtractFailure::Encrypted;
                }
                Reason = QStringLiteral("ooxml-cfb");
                return ExtractFailure::Unsupported;
            }
            if (!Bytes.startsWith("PK")) {
                Reason = QStringLiteral("not-zip");
                return ExtractFailure::Corrupt;
            }
            std::vector<ZipEntry> Entries;
            quint64 DirectoryStart = 0;
            if (const auto Failure = ReadZipDirectory(Bytes, Entries, DirectoryStart, Reason); Failure != ExtractFailure::None) return Failure;
            // 본문 부분과 읽는 순서: 묶음(공유 문자열 → 시트, 슬라이드, 구역) 안에서는 번호 순.
            struct Part { const ZipEntry* entry_; int group_; qint64 number_; };
            std::vector<Part> Parts;
            for (const auto& Entry : Entries) {
                const auto& Path = Entry.name_;
                if (!Path.endsWith(u".xml")) continue;
                int Group = -1;
                switch (Format) {
                case ExtractFormat::Docx: if (Path == u"word/document.xml") Group = 0; break;
                case ExtractFormat::Pptx: if (Path.startsWith(u"ppt/slides/slide")) Group = 0; break;
                case ExtractFormat::Xlsx:
                    if (Path == u"xl/sharedStrings.xml") Group = 0;
                    else if (Path.startsWith(u"xl/worksheets/sheet")) Group = 1;
                    break;
                default: if (Path.startsWith(u"Contents/section")) Group = 0; break;   // hwpx
                }
                if (Group >= 0) Parts.push_back({&Entry, Group, TrailingNumber(Path)});
            }
            std::stable_sort(Parts.begin(), Parts.end(), [](const Part& A, const Part& B) {
                return A.group_ != B.group_ ? A.group_ < B.group_ : A.number_ < B.number_;
            });
            quint64 Budget = ZipInflateBudget;
            std::unique_ptr<char[]> Buffer;
            for (const auto& Part : Parts) {
                if (Sink.Full()) break;
                const auto& Entry = *Part.entry_;
                if (Entry.flags_ & 0x01) {
                    Reason = QStringLiteral("zip-encrypted");
                    return ExtractFailure::Encrypted;
                }
                if (Entry.method_ != 0 && Entry.method_ != 8) {
                    Reason = QStringLiteral("zip-method");
                    return ExtractFailure::Unsupported;
                }
                const quint64 Local = Entry.local_;
                if (Local + 30 > DirectoryStart || U32(Bytes, Local) != 0x04034b50) {
                    Reason = QStringLiteral("zip-local-header");
                    return ExtractFailure::Corrupt;
                }
                const quint64 Data = Local + 30 + U16(Bytes, Local + 26) + U16(Bytes, Local + 28);
                if (Data + Entry.compressed_ > DirectoryStart) {
                    Reason = QStringLiteral("zip-local-range");
                    return ExtractFailure::Corrupt;
                }
                if ((Entry.method_ == 0 && Entry.size_ != Entry.compressed_)
                    || (Entry.method_ == 8 && quint64(Entry.size_) > quint64(Entry.compressed_) * MaxDeflateRatio + 64)) {
                    Reason = QStringLiteral("zip-size-ratio");
                    return ExtractFailure::Corrupt;
                }
                if (Entry.size_ == 0) continue;
                const auto Input = Bytes.sliced(qsizetype(Data), qsizetype(Entry.compressed_));
                XmlText Xml(Sink);
                auto State = XmlText::State::More;
                if (Entry.method_ == 0) {
                    if (quint64(Entry.size_) > Budget) {
                        Sink.MarkTruncated();
                        Reason = QStringLiteral("zip-inflate-budget");
                        return ExtractFailure::None;
                    }
                    Budget -= Entry.size_;
                    State = Xml.Feed(Input);
                } else {
                    constexpr qsizetype Chunk = 64 * 1024;
                    if (!Buffer) Buffer = std::make_unique<char[]>(Chunk);
                    z_stream Stream{};
                    Stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(Input.data()));
                    Stream.avail_in = uInt(Input.size());
                    if (inflateInit2(&Stream, -MAX_WBITS) != Z_OK) {
                        Reason = QStringLiteral("zip-inflate-init");
                        return ExtractFailure::MemoryLimit;
                    }
                    const auto End = qScopeGuard([&] { inflateEnd(&Stream); });
                    quint64 Produced = 0;
                    bool Finished = false;
                    while (!Finished && State == XmlText::State::More) {
                        Stream.next_out = reinterpret_cast<Bytef*>(Buffer.get());
                        Stream.avail_out = uInt(Chunk);
                        const auto Code = inflate(&Stream, Z_NO_FLUSH);
                        const auto Got = quint64(Chunk - qsizetype(Stream.avail_out));
                        if (Code == Z_STREAM_END) Finished = true;
                        else if (Code != Z_OK) {
                            Reason = Code == Z_BUF_ERROR ? QStringLiteral("zip-inflate-truncated") : QStringLiteral("zip-inflate-data");
                            return ExtractFailure::Corrupt;
                        }
                        Produced += Got;
                        // 선언한 크기보다 많이 풀리면 머리가 거짓이다.
                        if (Produced > Entry.size_) {
                            Reason = QStringLiteral("zip-size-mismatch");
                            return ExtractFailure::Corrupt;
                        }
                        if (Got > Budget) {
                            Sink.MarkTruncated();
                            Reason = QStringLiteral("zip-inflate-budget");
                            return ExtractFailure::None;
                        }
                        Budget -= Got;
                        if (Got) State = Xml.Feed(QByteArrayView(Buffer.get(), qsizetype(Got)));
                    }
                }
                if (State == XmlText::State::Dtd) {
                    Reason = QStringLiteral("xml-dtd");
                    return ExtractFailure::Corrupt;
                }
                if (State != XmlText::State::Done) {
                    Reason = QStringLiteral("xml-invalid");
                    return ExtractFailure::Corrupt;
                }
            }
            return ExtractFailure::None;
        }

        bool ReadBookText(const QByteArray& Bytes, bool Epub, TextSink& Sink)
        {
            using namespace document::epub::detail;
            XhtmlEntities Entities;
            QXmlStreamReader Xml(Bytes);
            if (Epub) Xml.setEntityResolver(&Entities);
            while (!Xml.atEnd() && !Xml.isStartElement()) {
                Xml.readNext();
                if (Xml.isDTD()) {
                    if (!Epub || !PassiveDoctype(Xml)) return false;
                    Entities.enabled_ = true;
                }
            }
            if (!Xml.isStartElement() || Xml.name() != (Epub ? u"html" : u"FictionBook")) return false;
            int Depth = 1, Body = 0, Skip = 0;
            bool FoundBody = false;
            while (!Xml.atEnd()) {
                Xml.readNext();
                if (Xml.isDTD()) return false;
                if (Xml.isStartElement()) {
                    ++Depth;
                    const auto Name = Xml.name();
                    if (Depth == 2 && Name == u"body") {
                        Body = Depth;
                        FoundBody = true;
                    }
                    if (!Body || Skip) continue;
                    if (Name == u"script" || Name == u"style") Skip = Depth;
                    if (Name == u"br") Sink.Append(u'\n');
                } else if (Xml.isEndElement()) {
                    if (Body && !Skip) {
                        const auto Name = Xml.name();
                        if (Name == u"p" || Name == u"div" || Name == u"section" || Name == u"title" || Name == u"li"
                            || Name == u"v" || Name == u"stanza" || Name == u"td" || Name == u"th"
                            || Name == u"h1" || Name == u"h2" || Name == u"h3" || Name == u"h4" || Name == u"h5" || Name == u"h6")
                            Sink.Append(u'\n');
                    }
                    if (Depth == Body) {
                        Sink.Append(u'\n');
                        Body = 0;
                    }
                    if (Depth == Skip) Skip = 0;
                    --Depth;
                } else if (Body && !Skip && Xml.isCharacters()) {
                    Sink.Append(Xml.text());
                }
                // 상한에 이르면 앞부분까지만 낸다(v1은 여기서 문서를 통째로 버렸다).
                if (Sink.Full()) return true;
            }
            return FoundBody && !Xml.hasError();
        }

        ExtractFailure BookText(QByteArrayView Bytes, bool Epub, TextSink& Sink, QString& Reason)
        {
            const auto Data = QByteArray::fromRawData(Bytes.data(), Bytes.size());
            if (!Epub) {
                if (ReadBookText(Data, false, Sink)) return ExtractFailure::None;
                Reason = QStringLiteral("fb2-invalid");
                return ExtractFailure::Corrupt;
            }
            const auto Book = document::epub::PublicationSession::Open(Data);
            const auto Index = Book ? Book->Index() : document::epub::PackageResult{};
            if (!Index) {
                Reason = QStringLiteral("epub-index");
                return ExtractFailure::Corrupt;
            }
            qint64 Total = 0;
            for (const auto& Item : Index.publication_["spine"].toArray()) {
                if (Sink.Full()) break;
                const auto Resource = Book->ReadValidatedResource(Item.toObject()["path"].toString());
                if (!Resource || Resource.bytes_.size() > qsizetype(MaxExtractInput) || (Total += Resource.bytes_.size()) > 4ll * MaxExtractInput
                    || !ReadBookText(Resource.bytes_, true, Sink)) {
                    Reason = QStringLiteral("epub-chapter");
                    return ExtractFailure::Corrupt;
                }
            }
            return ExtractFailure::None;
        }

        // pdfium은 프로세스마다 한 번만 초기화한다. 상주 워커는 문서마다 초기화·해제하던 비용을 아낀다.
        bool PdfReady()
        {
            static const bool Ready = [] {
                const auto Library = QDir::toNativeSeparators(QCoreApplication::applicationDirPath() + "/pdfium.dll").toStdWString();
                if (!LoadLibraryExW(Library.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32)) return false;
                FPDF_InitLibrary();
                return true;
            }();
            return Ready;
        }

        ExtractFailure PdfText(QByteArrayView Bytes, TextSink& Sink, QString& Reason)
        {
            if (!PdfReady()) {
                Reason = QStringLiteral("pdfium-load");
                return ExtractFailure::Unavailable;
            }
            const auto Doc = FPDF_LoadMemDocument64(Bytes.data(), size_t(Bytes.size()), nullptr);
            if (!Doc) {
                const auto Error = FPDF_GetLastError();
                if (Error == FPDF_ERR_PASSWORD || Error == FPDF_ERR_SECURITY) {
                    Reason = QStringLiteral("pdf-encrypted");
                    return ExtractFailure::Encrypted;
                }
                Reason = QStringLiteral("pdf-load %1").arg(Error);
                return ExtractFailure::Corrupt;
            }
            const auto Close = qScopeGuard([&] { FPDF_CloseDocument(Doc); });
            std::vector<unsigned short> Chars;
            for (int I = 0, N = FPDF_GetPageCount(Doc); I < N && !Sink.Full(); ++I) {
                const auto Page = FPDF_LoadPage(Doc, I);
                if (!Page) {
                    Reason = QStringLiteral("pdf-page");
                    return ExtractFailure::Corrupt;
                }
                const auto ClosePage = qScopeGuard([&] { FPDF_ClosePage(Page); });
                const auto Body = FPDFText_LoadPage(Page);
                if (!Body) {
                    Reason = QStringLiteral("pdf-text");
                    return ExtractFailure::Corrupt;
                }
                const auto CloseBody = qScopeGuard([&] { FPDFText_ClosePage(Body); });
                const int Count = FPDFText_CountChars(Body);
                if (Count < 0) {
                    Reason = QStringLiteral("pdf-text");
                    return ExtractFailure::Corrupt;
                }
                // 남은 상한보다 조금 더(잘림을 알 수 있게)만 꺼낸다.
                const int Want = int(std::min<qint64>(Count, qint64(MaxExtractChars) + 1));
                Chars.resize(size_t(Want) + 1);
                const int Used = FPDFText_GetText(Body, 0, Want, Chars.data());
                if (Used > 1) Sink.Append(QStringView(reinterpret_cast<const char16_t*>(Chars.data()), Used - 1));
                if (Want < Count) Sink.MarkTruncated();
                Sink.LineBreak();
            }
            return ExtractFailure::None;
        }

        ExtractFailure CompoundText(QByteArrayView Bytes, ExtractFormat Format, TextSink& Sink, QString& Reason)
        {
            CompoundFile File;
            if (const auto Failure = File.Open(Bytes, Reason); Failure != ExtractFailure::None) {
                if (Failure != ExtractFailure::Unsupported) return Failure;
                // CFB가 아니다. .doc 이름의 RTF·일반 텍스트(D: 구형 .doc 138개 중 27개)는 그 형식대로 읽는다.
                const auto Start = Bytes.first(std::min<qsizetype>(Bytes.size(), 64)).trimmed();
                if (Format == ExtractFormat::Doc && Start.startsWith("{\\rtf")) {
                    Reason = QStringLiteral("doc-rtf");
                    return ExtractRtfText(Bytes, Sink, Reason);
                }
                if (Format == ExtractFormat::Doc && Sniff(Bytes).kind_ == SniffKind::Text) {
                    auto Decoded = document::DecodeDocumentText(QByteArray::fromRawData(Bytes.data(), Bytes.size()));
                    if (Decoded.HasValue()) {
                        Reason = QStringLiteral("doc-plain-text");
                        Sink.Append(Decoded.Value().text_);
                        return ExtractFailure::None;
                    }
                }
                if (Start.startsWith("<")) Reason = QStringLiteral("not-cfb-markup");
                else if (Start.startsWith("PK")) Reason = QStringLiteral("not-cfb-zip");
                return Failure;
            }
            switch (Format) {
            case ExtractFormat::Doc: return ExtractWordText(File, Sink, Reason);
            case ExtractFormat::Xls: return ExtractExcelText(File, Sink, Reason);
            case ExtractFormat::Ppt: return ExtractPowerPointText(File, Sink, Reason);
            default: return ExtractHwp5Text(File, Sink, Reason);
            }
        }
    }

    ExtractFormat FormatFromExtension(QStringView Extension)
    {
        static constexpr std::pair<QStringView, ExtractFormat> Formats[]{
            {u"docx", ExtractFormat::Docx}, {u"xlsx", ExtractFormat::Xlsx}, {u"pptx", ExtractFormat::Pptx}, {u"hwpx", ExtractFormat::Hwpx},
            {u"hwp", ExtractFormat::Hwp}, {u"doc", ExtractFormat::Doc}, {u"xls", ExtractFormat::Xls}, {u"ppt", ExtractFormat::Ppt},
            {u"pdf", ExtractFormat::Pdf}, {u"epub", ExtractFormat::Epub}, {u"fb2", ExtractFormat::Fb2}, {u"rtf", ExtractFormat::Rtf},
        };
        for (const auto& [Name, Format] : Formats)
            if (Extension.compare(Name, Qt::CaseInsensitive) == 0) return Format;
        return ExtractFormat::None;
    }

    QStringView FormatExtension(ExtractFormat Format)
    {
        switch (Format) {
        case ExtractFormat::Docx: return u"docx";
        case ExtractFormat::Xlsx: return u"xlsx";
        case ExtractFormat::Pptx: return u"pptx";
        case ExtractFormat::Hwpx: return u"hwpx";
        case ExtractFormat::Hwp: return u"hwp";
        case ExtractFormat::Doc: return u"doc";
        case ExtractFormat::Xls: return u"xls";
        case ExtractFormat::Ppt: return u"ppt";
        case ExtractFormat::Pdf: return u"pdf";
        case ExtractFormat::Epub: return u"epub";
        case ExtractFormat::Fb2: return u"fb2";
        case ExtractFormat::Rtf: return u"rtf";
        default: return {};
        }
    }

    QStringView FailureName(ExtractFailure Failure)
    {
        switch (Failure) {
        case ExtractFailure::None: return u"none";
        case ExtractFailure::Encrypted: return u"encrypted";
        case ExtractFailure::Corrupt: return u"corrupt";
        case ExtractFailure::Unsupported: return u"unsupported";
        case ExtractFailure::Timeout: return u"timeout";
        case ExtractFailure::Crash: return u"crash";
        case ExtractFailure::MemoryLimit: return u"memory";
        case ExtractFailure::Cancelled: return u"cancelled";
        case ExtractFailure::TooLarge: return u"too-large";
        case ExtractFailure::Unavailable: return u"unavailable";
        }
        return u"unknown";
    }

    TextSink::TextSink(qsizetype Limit) : limit_(std::max<qsizetype>(0, Limit))
    {
        text_.reserve(std::min<qsizetype>(limit_, 64 * 1024));
    }

    void TextSink::push(char16_t Unit)
    {
        if (truncated_) return;
        if (text_.size() >= limit_) {
            // 상한에 딱 맞은 본문 뒤의 공백·줄바꿈은 잘림이 아니다. 글자가 하나라도 더 오면 잘림이다.
            if (!Whitespace(Unit)) truncated_ = true;
            return;
        }
        text_.append(QChar(Unit));
    }

    void TextSink::Append(char16_t Unit)
    {
        if (truncated_) return;
        if (high_) {
            const auto High = high_;
            high_ = 0;
            if (QChar::isLowSurrogate(Unit)) {
                carriage_ = false;
                if (text_.size() + 2 > limit_) {
                    truncated_ = true;
                    return;
                }
                text_.append(QChar(High));
                text_.append(QChar(Unit));
                return;
            }
        }
        if (QChar::isHighSurrogate(Unit)) {
            high_ = Unit;
            return;
        }
        if (QChar::isLowSurrogate(Unit)) return;
        if (Unit < 0x20) {
            if (Unit == u'\n') {
                if (!carriage_) push(u'\n');
                carriage_ = false;
                return;
            }
            carriage_ = Unit == u'\r';
            if (Unit == u'\r' || Unit == 0x0B || Unit == 0x0C) push(u'\n');
            else if (Unit == u'\t') push(u'\t');
            return;
        }
        carriage_ = false;
        push(Unit);
    }

    void TextSink::Append(QStringView Text)
    {
        for (const auto Unit : Text) {
            if (truncated_) return;
            Append(char16_t(Unit.unicode()));
        }
    }

    void TextSink::AppendLatin1(QByteArrayView Text)
    {
        for (const char Byte : Text) {
            if (truncated_) return;
            Append(char16_t(quint8(Byte)));
        }
    }

    void TextSink::LineBreak()
    {
        high_ = 0;
        carriage_ = false;
        if (!text_.isEmpty() && text_.back() != u'\n') push(u'\n');
    }

    QString TextSink::Take()
    {
        high_ = 0;
        auto Result = std::move(text_).trimmed();
        text_.clear();
        return Result;
    }

    QString SanitizeExtractedText(QStringView Text)
    {
        TextSink Sink(Text.size());
        Sink.Append(Text);
        return Sink.Take();
    }

    ExtractOutcome ExtractInProcess(QByteArrayView Bytes, ExtractFormat Format, quint32 MaxChars)
    {
        if (Bytes.isEmpty()) return ExtractOutcome::Fail(ExtractFailure::Corrupt, QStringLiteral("empty-input"));
        if (Bytes.size() > qsizetype(MaxExtractInput)) return ExtractOutcome::Fail(ExtractFailure::TooLarge, QStringLiteral("input-size"));
        TextSink Sink(std::min(MaxChars, MaxExtractChars));
        QString Reason;
        ExtractFailure Failure = ExtractFailure::None;
        switch (Format) {
        case ExtractFormat::Docx: case ExtractFormat::Xlsx: case ExtractFormat::Pptx: case ExtractFormat::Hwpx:
            Failure = ZipXmlText(Bytes, Format, Sink, Reason);
            break;
        case ExtractFormat::Epub: case ExtractFormat::Fb2:
            Failure = BookText(Bytes, Format == ExtractFormat::Epub, Sink, Reason);
            break;
        case ExtractFormat::Pdf:
            Failure = PdfText(Bytes, Sink, Reason);
            break;
        case ExtractFormat::Doc: case ExtractFormat::Xls: case ExtractFormat::Ppt: case ExtractFormat::Hwp:
            Failure = CompoundText(Bytes, Format, Sink, Reason);
            break;
        case ExtractFormat::Rtf:
            Failure = ExtractRtfText(Bytes, Sink, Reason);
            break;
        default:
            Failure = ExtractFailure::Unsupported;
            Reason = QStringLiteral("format");
            break;
        }
        if (Failure != ExtractFailure::None) return ExtractOutcome::Fail(Failure, Reason);
        ExtractOutcome Result;
        Result.status_ = Sink.Truncated() ? ExtractStatus::Truncated : ExtractStatus::Success;
        Result.reason_ = Reason;
        Result.text_ = Sink.Take();
        return Result;
    }
}
