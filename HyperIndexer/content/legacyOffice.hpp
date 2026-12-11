#pragma once
/// 모듈
#include "extract.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QByteArray>
#include <QByteArrayView>
#include <QString>
#include <QStringView>

struct IStorage;

namespace hc::index::content
{
    // 메모리 위 OLE 복합 문서(CFB). UniqueLibs/document/hwpInputInspection.cpp와 같이 HGLOBAL 위 ILockBytes를
    // StgOpenStorageOnILockBytes로 연다. 파일을 열지 않으므로 Low IL 샌드박스 워커 안에서도 동작한다.
    class CompoundFile
    {
    public:
        enum class Read : quint8 { Ok, Missing, TooLarge, Failed };

        CompoundFile() = default;
        ~CompoundFile();
        CompoundFile(const CompoundFile&) = delete;
        CompoundFile& operator=(const CompoundFile&) = delete;

        // CFB 표식이 없으면 Unsupported, 열기 실패는 Corrupt.
        ExtractFailure Open(QByteArrayView Bytes, QString& Reason);
        // Path는 "/"로 하위 저장소를 잇는다(예: "BodyText/Section0"). 스트림 크기가 MaxBytes 또는 원본 크기를 넘으면
        // 읽지 않고 TooLarge — 스트림 데이터는 원본 섹터 안에 있어야 하므로 원본보다 큰 길이는 거짓이다.
        Read ReadStream(QStringView Path, quint64 MaxBytes, QByteArray& Out) const;
        bool Exists(QStringView Path) const;

    private:
        IStorage* root_ = nullptr;
        quint64 size_ = 0;
    };

    // [MS-DOC] Word 97–2003: FIB → 표 스트림의 CLX 조각 표 → 조각마다 CP1252(압축) 또는 UTF-16 텍스트.
    ExtractFailure ExtractWordText(const CompoundFile& File, TextSink& Sink, QString& Reason);
    // [MS-XLS] BIFF8 Workbook: BOUNDSHEET 시트 이름, SST(+CONTINUE), LABELSST·LABEL·RSTRING.
    ExtractFailure ExtractExcelText(const CompoundFile& File, TextSink& Sink, QString& Reason);
    // [MS-PPT] PowerPoint Document의 TextCharsAtom(UTF-16)·TextBytesAtom(Latin-1). 마스터 슬라이드는 건너뛴다.
    ExtractFailure ExtractPowerPointText(const CompoundFile& File, TextSink& Sink, QString& Reason);
    // 한글 5.0: FileHeader 속성, BodyText/Section* raw deflate, HWPTAG_PARA_TEXT (hwp5Text.cpp).
    ExtractFailure ExtractHwp5Text(const CompoundFile& File, TextSink& Sink, QString& Reason);
    // .doc 이름으로 저장된 RTF(워드패드·옛 편집기). 글꼴표의 \fcharset으로 \'hh 바이트의 코드 페이지를 고르고,
    // \uN·\ucN, 필드 결과, 이진·그림 대상 건너뛰기를 처리한다 (rtfText.cpp). D: 구형 .doc 138개 중 22개가 RTF였다.
    ExtractFailure ExtractRtfText(QByteArrayView Bytes, TextSink& Sink, QString& Reason);
}
