#pragma once
/// 모듈
#include "extract.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QByteArray>
#include <QByteArrayView>
#include <QString>
#include <QStringView>

namespace hc::index::content
{
    // 끝까지 읽기 전에 보는 앞부분 크기.
    constexpr qsizetype SniffBytes = 4096;

    // 연구(2026-12-10, D: 512 KiB 이하 전수)에서 후보가 200개 이상이고 99% 이상이 이진이던 확장자 38개.
    // 이 목록으로 열기 287,561회(−10.6%), 읽기 9.29 GiB를 줄이고 잃는 본문은 6.6 MB였다.
    // Path는 파일 이름이나 경로, 또는 점 없는 확장자도 된다.
    bool IsDeniedExtension(QStringView Path);

    enum class SniffKind : quint8
    {
        Empty,      // 0바이트
        Text,       // 본문 후보 — 끝까지 읽고 디코딩한다
        Binary,     // NUL 또는 제어 문자가 있다
        Document,   // 알려진 문서 컨테이너 표식(CFB, ZIP, PDF)
    };

    enum class ContainerKind : quint8 { None, Cfb, Zip, Pdf, Xml, Rtf };

    struct SniffResult
    {
        SniffKind kind_ = SniffKind::Empty;
        ContainerKind container_ = ContainerKind::None;
        bool utf16_ = false;        // UTF-16 BOM
        qsizetype controls_ = 0;    // 앞부분의 NUL·제어 문자 수
    };

    // 앞부분(최대 SniffBytes)만 보고 판정한다. 일반 텍스트의 최종 판정(UniqueLibs/document/documentTextCodec의 디코딩 +
    // contentIndex의 제어 문자 거부)은 NUL·제어 문자가 하나라도 있으면 버리므로, 앞부분에 하나라도 있으면 이진으로 본다.
    // 비율 기준을 두면 결국 버려질 파일을 끝까지 읽게 될 뿐이다. UTF-8·CP949의 다중 바이트 글자는 0x20 미만 바이트를 쓰지
    // 않으므로 바이트 단위 검사가 글자 단위 검사와 같다.
    SniffResult Sniff(QByteArrayView Head);

    // 문서 확장자가 기대하는 컨테이너인가. fb2는 XML 텍스트라 컨테이너 표식 없이 텍스트로도 맞다.
    bool ContainerMatches(ExtractFormat Format, const SniffResult& Sniff);

    enum class ReadVerdict : quint8
    {
        Read,           // Bytes에 전체 내용이 있다
        Denied,         // 제외 확장자 또는 로컬 읽기 불가 속성 — 내용을 읽지 않았다
        Binary,         // 앞부분만 읽고 버렸다
        Empty,
        Unreadable,     // 열기·읽기 실패
        SizeChanged,    // 읽는 사이 크기가 달라짐
    };

    struct CandidateRead
    {
        ReadVerdict verdict_ = ReadVerdict::Unreadable;
        SniffResult sniff_;
        qint64 bytesRead_ = 0;
        bool opened_ = false;
    };

    // contentIndex.cpp가 지금 하는 "전체 읽기 → 판정"을 "거부 목록 → 앞 4 KB 스니프 → 나머지 읽기"로 바꾼 것.
    // 문서 형식(Document)은 거부 목록·이진 판정을 건너뛰고 끝까지 읽는다(컨테이너 대조는 호출자가 ContainerMatches로).
    // ExpectedSize는 열거에서 본 크기이고, 읽은 길이가 다르면 SizeChanged다.
    CandidateRead ReadContentCandidate(const QString& Path, qint64 ExpectedSize, bool Document, QByteArray& Bytes);
}
