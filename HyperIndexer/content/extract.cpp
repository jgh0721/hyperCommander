#include "stdafx.h"
#include "extract.hpp"
#include "commonLibs/win/restrictedEnvironment.hpp"
#include "commonLibs/document/epub/epubArchive.hpp"
#include <QJsonArray>
#include <QBuffer>
#include <QElapsedTimer>
#include <QScopeGuard>
#include <QXmlStreamReader>
#include <QtCore/private/qzipreader_p.h>
#include <QtCore/qt_windows.h>
#include <filtereg.h>
#include <filterr.h>
#include <shlwapi.h>
#include <wrl/client.h>
#include <fpdfview.h>
#include <fpdf_text.h>
#include <iterator>
#include <vector>

namespace hc::index
{
    namespace
    {
        constexpr DWORD MaxInput = 16u << 20;
        constexpr DWORD MaxOutput = 4u << 20;
        constexpr DWORD TimeoutMs = 5000;

        struct Handle {
            HANDLE value_ = nullptr;
            ~Handle() { if (value_) CloseHandle(value_); }
            Handle(const Handle&) = delete;
            Handle() = default;
        };

        QString XmlBody(const QByteArray& Bytes, const QString& Format)
        {
            QBuffer Device;
            Device.setData(Bytes);
            Device.open(QIODevice::ReadOnly);
            QZipReader Archive(&Device);
            QString Text;
            if (Archive.count() > 8000) return {};
            qint64 Total = 0;
            for (const auto& Item : Archive.fileInfoList()) {
                const auto& Path = Item.filePath;
                if (!Item.isFile || !Path.endsWith(".xml")) continue;
                const bool Body = Format == "docx" ? Path == "word/document.xml"
                    : Format == "pptx" ? Path.startsWith("ppt/slides/slide")
                    : Format == "xlsx" ? Path == "xl/sharedStrings.xml" || Path.startsWith("xl/worksheets/sheet")
                    : Path.startsWith("Contents/section");
                if (!Body || Item.size <= 0) continue;
                if (Item.size > MaxInput || (Total += Item.size) > 4ull * MaxInput) return {};
                const auto Data = Archive.fileData(Path);
                if (Data.size() != Item.size) return {};
                QXmlStreamReader Xml(Data);
                while (!Xml.atEnd()) {
                    Xml.readNext();
                    if (Xml.isDTD()) return {};
                    if (Xml.isStartElement() && Xml.name() == u"t") Text += Xml.readElementText();
                    if (Xml.isEndElement() && (Xml.name() == u"p" || Xml.name() == u"si" || Xml.name() == u"c")) Text += u'\n';
                    if (Text.size() > MaxOutput / 2) return {};
                }
                if (Xml.hasError()) return {};
            }
            return Text.trimmed();
        }

        bool ReadBookText(const QByteArray& Bytes, bool Epub, QString& Text)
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
                    if (Name == u"br") Text += u'\n';
                } else if (Xml.isEndElement()) {
                    if (Body && !Skip) {
                        const auto Name = Xml.name();
                        if (Name == u"p" || Name == u"div" || Name == u"section" || Name == u"title" || Name == u"li"
                            || Name == u"v" || Name == u"stanza" || Name == u"td" || Name == u"th"
                            || Name == u"h1" || Name == u"h2" || Name == u"h3" || Name == u"h4" || Name == u"h5" || Name == u"h6")
                            Text += u'\n';
                    }
                    if (Depth == Body) { Text += u'\n'; Body = 0; }
                    if (Depth == Skip) Skip = 0;
                    --Depth;
                } else if (Body && !Skip && Xml.isCharacters()) {
                    Text += Xml.text();
                }
                if (Text.size() > MaxOutput / 2) return false;
            }
            return FoundBody && !Xml.hasError();
        }

        QString BookBody(const QByteArray& Bytes, bool Epub)
        {
            QString Text;
            if (!Epub) return ReadBookText(Bytes, false, Text) ? Text.trimmed() : QString{};
            const auto Book = document::epub::PublicationSession::Open(Bytes);
            const auto Index = Book->Index();
            if (!Index) return {};
            qint64 Total = 0;
            for (const auto& Item : Index.publication_["spine"].toArray()) {
                const auto Resource = Book->ReadValidatedResource(Item.toObject()["path"].toString());
                if (!Resource || Resource.bytes_.size() > MaxInput || (Total += Resource.bytes_.size()) > 4ull * MaxInput
                    || !ReadBookText(Resource.bytes_, true, Text)) return {};
            }
            return Text.trimmed();
        }

        QString PdfBody(const QByteArray& Bytes)
        {
            const auto Library = QDir::toNativeSeparators(QCoreApplication::applicationDirPath() + "/pdfium.dll").toStdWString();
            if (!LoadLibraryExW(Library.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32)) return {};
            FPDF_InitLibrary();
            const auto Destroy = qScopeGuard([] { FPDF_DestroyLibrary(); });
            const auto Doc = FPDF_LoadMemDocument64(Bytes.constData(), size_t(Bytes.size()), nullptr);
            if (!Doc) return {};
            const auto Close = qScopeGuard([&] { FPDF_CloseDocument(Doc); });
            QString Text;
            for (int I = 0, N = FPDF_GetPageCount(Doc); I < N; ++I) {
                const auto Page = FPDF_LoadPage(Doc, I);
                if (!Page) return {};
                const auto ClosePage = qScopeGuard([&] { FPDF_ClosePage(Page); });
                const auto Body = FPDFText_LoadPage(Page);
                if (!Body) return {};
                const auto CloseBody = qScopeGuard([&] { FPDFText_ClosePage(Body); });
                const int Count = FPDFText_CountChars(Body);
                if (Count < 0 || Text.size() + Count >= MaxOutput / 2) return {};
                std::vector<unsigned short> Chars(size_t(Count) + 1);
                const int Used = FPDFText_GetText(Body, 0, Count, Chars.data());
                if (Used > 0) Text += QString::fromUtf16(reinterpret_cast<const char16_t*>(Chars.data()), Used - 1);
                Text += u'\n';
            }
            return Text.trimmed();
        }

        QString FilterBody(const QByteArray& Bytes, const QString& Format)
        {
            using Microsoft::WRL::ComPtr;
            if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return {};
            const auto Cleanup = qScopeGuard([] { CoUninitialize(); });
            ComPtr<ILoadFilter> Loader;
            // CLSID_FilterRegistration from the Windows SDK filtereg.idl.
            constexpr CLSID Registration{0x9e175b8d,0xf52a,0x11d8,{0xb9,0xa5,0x50,0x50,0x54,0x50,0x30,0x30}};
            if (FAILED(CoCreateInstance(Registration, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Loader)))) return {};
            ComPtr<IStream> Stream;
            Stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(Bytes.constData()), UINT(Bytes.size())));
            const auto Ext = ("." + Format).toStdWString();
            FILTERED_DATA_SOURCES Source{Ext.c_str(), nullptr, nullptr, nullptr};
            ComPtr<IFilter> Filter;
            if (!Stream || FAILED(Loader->LoadIFilterFromStream(Stream.Get(), &Source, nullptr, FALSE, nullptr, nullptr, nullptr, &Filter)) || !Filter) return {};
            ULONG Flags = 0;
            if (FAILED(Filter->Init(IFILTER_INIT_CANON_PARAGRAPHS | IFILTER_INIT_CANON_SPACES, 0, nullptr, &Flags))) return {};
            STAT_CHUNK Chunk{};
            QString Text;
            while (Filter->GetChunk(&Chunk) == S_OK) {
                if (!(Chunk.flags & CHUNK_TEXT)) continue;
                wchar_t Buffer[4096];
                for (;;) {
                    ULONG Count = DWORD(std::size(Buffer));
                    const auto Hr = Filter->GetText(&Count, Buffer);
                    if (FAILED(Hr) || Count == 0 || Count > std::size(Buffer)) break;
                    Text += QString::fromWCharArray(Buffer, Count);
                    if (Text.size() > MaxOutput / 2) return {};
                    if (Hr == FILTER_S_LAST_TEXT) break;
                }
                Text += u' ';
            }
            return Text.trimmed();
        }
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
        if (!Section || !InputSize || InputSize > MaxInput || !DocumentFormat(Extension)) return 2;
        const auto Data = static_cast<char*>(MapViewOfFile(reinterpret_cast<HANDLE>(Section), FILE_MAP_READ | FILE_MAP_WRITE,
            0, 0, sizeof(DWORD) + size_t(InputSize) + MaxOutput));
        if (!Data) return 3;
        const auto Unmap = qScopeGuard([&] { UnmapViewOfFile(Data); });
        const auto Bytes = QByteArray::fromRawData(Data + sizeof(DWORD), InputSize);
        const auto Text = Extension == "pdf" ? PdfBody(Bytes)
            : Extension == "epub" || Extension == "fb2" ? BookBody(Bytes, Extension == "epub")
            : Extension.endsWith('x') ? XmlBody(Bytes, Extension) : FilterBody(Bytes, Extension);
        const auto Utf8 = Text.toUtf8();
        if (Utf8.isEmpty() || Utf8.size() > MaxOutput) return 4;
        const DWORD Length = DWORD(Utf8.size());
        memcpy(Data + sizeof(DWORD) + InputSize, Utf8.constData(), Length);
        memcpy(Data, &Length, sizeof(Length));
        return 0;
    }

    QString ExtractDocument(const QString& Extension, const QByteArray& Bytes, const std::atomic_bool& Stop)
    {
        if (Stop || !DocumentFormat(Extension) || Bytes.isEmpty() || Bytes.size() > MaxInput) return {};
        Handle Original, Token, Mapping, Job;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT, &Original.value_)) return {};
        BYTE Admin[SECURITY_MAX_SID_SIZE], Users[SECURITY_MAX_SID_SIZE], Low[SECURITY_MAX_SID_SIZE];
        DWORD A = sizeof(Admin), U = sizeof(Users), L = sizeof(Low);
        if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, Admin, &A) || !CreateWellKnownSid(WinBuiltinUsersSid, nullptr, Users, &U)
            || !CreateWellKnownSid(WinLowLabelSid, nullptr, Low, &L)) return {};
        SID_AND_ATTRIBUTES Denied{Admin, 0}, Restricted{Users, 0};
        TOKEN_ELEVATION Elevation{};
        DWORD Returned = 0;
        if (!GetTokenInformation(Original.value_, TokenElevation, &Elevation, sizeof(Elevation), &Returned)) return {};
        if (!CreateRestrictedToken(Original.value_, DISABLE_MAX_PRIVILEGE, 1, &Denied, 0, nullptr,
            Elevation.TokenIsElevated ? 1 : 0, Elevation.TokenIsElevated ? &Restricted : nullptr, &Token.value_)) { qWarning() << "extract-token" << GetLastError(); return {}; }
        TOKEN_MANDATORY_LABEL Label{{Low, SE_GROUP_INTEGRITY}};
        if (!SetTokenInformation(Token.value_, TokenIntegrityLevel, &Label, sizeof(Label) + L)) return {};

        Job.value_ = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits{};
        Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
        Limits.BasicLimitInformation.ActiveProcessLimit = 1;
        Limits.ProcessMemoryLimit = 192ull << 20;
        if (!Job.value_ || !SetInformationJobObject(Job.value_, JobObjectExtendedLimitInformation, &Limits, sizeof(Limits))) return {};
        SECURITY_ATTRIBUTES Inherit{sizeof(Inherit), nullptr, TRUE};
        Mapping.value_ = CreateFileMappingW(INVALID_HANDLE_VALUE, &Inherit, PAGE_READWRITE, 0, DWORD(sizeof(DWORD) + Bytes.size() + MaxOutput), nullptr);
        if (!Mapping.value_) return {};
        const auto Data = static_cast<char*>(MapViewOfFile(Mapping.value_, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, 0));
        if (!Data) return {};
        const auto Unmap = qScopeGuard([&] { UnmapViewOfFile(Data); });
        memcpy(Data + sizeof(DWORD), Bytes.constData(), Bytes.size());

        SIZE_T Size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &Size);
        std::vector<char> Storage(Size);
        STARTUPINFOEXW Startup{};
        Startup.StartupInfo.cb = sizeof(Startup);
        Startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(Storage.data());
        if (!InitializeProcThreadAttributeList(Startup.lpAttributeList, 1, 0, &Size)) return {};
        const auto Release = qScopeGuard([&] { DeleteProcThreadAttributeList(Startup.lpAttributeList); });
        if (!UpdateProcThreadAttribute(Startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &Mapping.value_, sizeof(HANDLE), nullptr, nullptr)) return {};
        const auto Root = QCoreApplication::applicationDirPath();
        const auto Exe = QDir::toNativeSeparators(Root + "/hc-indexd.exe").toStdWString();
        auto Cmd = QStringLiteral("\"%1\" extract --section %2 --bytes %3 --format %4").arg(QString::fromStdWString(Exe))
            .arg(quintptr(Mapping.value_)).arg(Bytes.size()).arg(Extension).toStdWString();
        auto Env = win::RestrictedEnvironment(qEnvironmentVariable("SystemRoot") + "/System32").join(QChar::Null).toStdWString();
        Env.push_back(0);
        PROCESS_INFORMATION Child{};
        if (!CreateProcessAsUserW(Token.value_, Exe.c_str(), Cmd.data(), nullptr, nullptr, TRUE,
            CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW,
            Env.data(), Root.toStdWString().c_str(), &Startup.StartupInfo, &Child)) { qWarning() << "extract-start" << GetLastError(); return {}; }
        const auto Close = qScopeGuard([&] { CloseHandle(Child.hThread); CloseHandle(Child.hProcess); });
        if (!AssignProcessToJobObject(Job.value_, Child.hProcess) || ResumeThread(Child.hThread) == DWORD(-1)) {
            qWarning() << "extract-job" << GetLastError();
            TerminateProcess(Child.hProcess, 1);
            WaitForSingleObject(Child.hProcess, INFINITE);
            return {};
        }
        QElapsedTimer Time;
        Time.start();
        while (WaitForSingleObject(Child.hProcess, 30) == WAIT_TIMEOUT) {
            if (Stop || Time.elapsed() >= TimeoutMs) {
                TerminateJobObject(Job.value_, 1);
                WaitForSingleObject(Child.hProcess, INFINITE);
                return {};
            }
        }
        DWORD Code = 1, Length = 0;
        if (!GetExitCodeProcess(Child.hProcess, &Code) || Code) return {};
        memcpy(&Length, Data, sizeof(Length));
        if (Length > MaxOutput) return {};
        return QString::fromUtf8(Data + sizeof(DWORD) + Bytes.size(), Length);
    }
}
