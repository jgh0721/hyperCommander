#include "stdafx.h"
#include "contentSniff.hpp"
#include "localFile.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QScopeGuard>
#include <QtEndian>
#include <algorithm>
#include <array>

namespace hc::index::content
{
    namespace
    {
        // 출처: content-index-study-20261210 src/analyze_full.py의 denyExts(512K 기준) — 후보 수 내림차순.
        constexpr std::array<QStringView, 38> DeniedExtensions{
            u"png", u"obj", u"dll", u"jpg", u"gz", u"a", u"qm", u"exe", u"mo", u"mihoyobin",
            u"webp", u"pyc", u"gif", u"ico", u"bmp", u"der", u"res", u"wav", u"pdb", u"qsb",
            u"ttf", u"zip", u"dcu", u"sys", u"qch", u"xz", u"p12", u"o", u"pyd", u"hyb",
            u"jpeg", u"avif", u"resources", u"doctree", u"dds", u"tiff", u"qsnap", u"bpl",
        };

        bool StartsWith(QByteArrayView Head, QByteArrayView Magic)
        {
            return Head.size() >= Magic.size() && Head.first(Magic.size()) == Magic;
        }

        // 0x09–0x0D는 QChar::isSpace가 공백으로 보므로 엔진이 받아들인다. 나머지 0x00–0x1F는 거부 대상.
        constexpr bool Rejected(char16_t Unit) { return Unit < 0x20 && (Unit < 0x09 || Unit > 0x0D); }
    }

    bool IsDeniedExtension(QStringView Path)
    {
        const auto Slash = std::max(Path.lastIndexOf(u'/'), Path.lastIndexOf(u'\\'));
        const auto Name = Path.sliced(Slash + 1);
        const auto Dot = Name.lastIndexOf(u'.');
        // 점이 없으면 이름 전체를 확장자로 본다(호출자가 suffix만 넘기는 경우). ".png"처럼 점으로 시작하는 이름은
        // 열거 규칙(scan.py: dot > 0)과 같이 확장자가 없는 파일이다.
        if (Dot == 0) return false;
        const auto Extension = Dot < 0 ? Name : Name.sliced(Dot + 1);
        if (Extension.isEmpty() || Extension.size() > 16) return false;
        return std::any_of(DeniedExtensions.begin(), DeniedExtensions.end(), [&](QStringView Denied) {
            return Extension.compare(Denied, Qt::CaseInsensitive) == 0;
        });
    }

    SniffResult Sniff(QByteArrayView Head)
    {
        SniffResult Result;
        Head = Head.first(std::min(Head.size(), SniffBytes));
        if (Head.isEmpty()) return Result;
        if (StartsWith(Head, "\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1")) Result.container_ = ContainerKind::Cfb;
        else if (StartsWith(Head, "PK\x03\x04") || StartsWith(Head, "PK\x05\x06")) Result.container_ = ContainerKind::Zip;
        // PDF 머리는 첫 1024바이트 안 어디에 있어도 된다(PDF 32000-1 부록 H 구현 관례).
        else if (Head.first(std::min<qsizetype>(Head.size(), 1024)).indexOf("%PDF-") >= 0) Result.container_ = ContainerKind::Pdf;
        if (Result.container_ != ContainerKind::None) {
            Result.kind_ = SniffKind::Document;
            return Result;
        }
        Result.utf16_ = StartsWith(Head, "\xff\xfe") || StartsWith(Head, "\xfe\xff");
        if (Result.utf16_) {
            const bool Little = static_cast<unsigned char>(Head[0]) == 0xff;
            for (qsizetype At = 2; At + 1 < Head.size(); At += 2) {
                const auto Unit = Little ? qFromLittleEndian<quint16>(Head.data() + At) : qFromBigEndian<quint16>(Head.data() + At);
                if (Rejected(Unit)) ++Result.controls_;
            }
        } else {
            for (const char Byte : Head)
                if (Rejected(static_cast<unsigned char>(Byte))) ++Result.controls_;
        }
        if (Result.controls_) {
            Result.kind_ = SniffKind::Binary;
            return Result;
        }
        const auto Start = Head.sliced(StartsWith(Head, "\xef\xbb\xbf") ? 3 : 0).trimmed();
        if (StartsWith(Start, "{\\rtf")) Result.container_ = ContainerKind::Rtf;
        else if (StartsWith(Start, "<?xml") || StartsWith(Start, "<FictionBook")) Result.container_ = ContainerKind::Xml;
        Result.kind_ = SniffKind::Text;
        return Result;
    }

    bool ContainerMatches(ExtractFormat Format, const SniffResult& Sniff)
    {
        switch (Format) {
        case ExtractFormat::Docx: case ExtractFormat::Xlsx: case ExtractFormat::Pptx: case ExtractFormat::Hwpx: case ExtractFormat::Epub:
            return Sniff.container_ == ContainerKind::Zip;
        case ExtractFormat::Doc: case ExtractFormat::Xls: case ExtractFormat::Ppt: case ExtractFormat::Hwp:
            return Sniff.container_ == ContainerKind::Cfb;
        case ExtractFormat::Pdf:
            return Sniff.container_ == ContainerKind::Pdf;
        case ExtractFormat::Fb2:
            return Sniff.kind_ == SniffKind::Text;
        case ExtractFormat::Rtf:
            return Sniff.container_ == ContainerKind::Rtf;
        default:
            return false;
        }
    }

    CandidateRead ReadContentCandidate(const QString& Path, qint64 ExpectedSize, bool Document, QByteArray& Bytes)
    {
        CandidateRead Result;
        Bytes.clear();
        if (!Document && IsDeniedExtension(Path)) {
            Result.verdict_ = ReadVerdict::Denied;
            return Result;
        }
        if (ExpectedSize <= 0) {
            Result.verdict_ = ReadVerdict::Empty;
            return Result;
        }
        bool Denied = false;
        const auto File = OpenLocalFile(Path, 0, &Denied);
        if (File == INVALID_HANDLE_VALUE) {
            if (Denied) Result.verdict_ = ReadVerdict::Denied;
            return Result;
        }
        const auto Close = qScopeGuard([&] { CloseHandle(File); });
        const auto Read = [&](char* Buffer, qint64 Size) -> qint64 {
            DWORD Done{};
            if (!ReadFile(File, Buffer, DWORD(std::min<qint64>(Size, MAXDWORD)), &Done, nullptr)) return -1;
            return Done;
        };
        Result.opened_ = true;
        // 앞부분과 나머지를 한 버퍼에 이어 받는다. 텍스트 후보면 다시 읽지 않는다.
        Bytes.resize(ExpectedSize + 1);
        const auto HeadWanted = std::min<qint64>(ExpectedSize, SniffBytes);
        const auto Head = Read(Bytes.data(), HeadWanted);
        if (Head < 0) {
            Bytes.clear();
            return Result;
        }
        Result.bytesRead_ = Head;
        Result.sniff_ = Sniff(QByteArrayView(Bytes.constData(), Head));
        if (!Document && Result.sniff_.kind_ != SniffKind::Text) {
            Bytes.clear();
            Result.verdict_ = Head == 0 ? ReadVerdict::Empty : ReadVerdict::Binary;
            return Result;
        }
        qint64 Total = Head;
        // 크기가 늘었는지 알기 위해 1바이트 더 청한다.
        while (Total < ExpectedSize + 1) {
            const auto Got = Read(Bytes.data() + Total, ExpectedSize + 1 - Total);
            if (Got < 0) {
                Bytes.clear();
                return Result;
            }
            if (Got == 0) break;
            Total += Got;
        }
        Result.bytesRead_ = Total;
        if (Total != ExpectedSize) {
            Bytes.clear();
            Result.verdict_ = ReadVerdict::SizeChanged;
            return Result;
        }
        Bytes.resize(Total);
        Result.verdict_ = ReadVerdict::Read;
        return Result;
    }
}
