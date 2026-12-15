#pragma once
#include <QString>
#include <QByteArray>
#include <QByteArrayView>
#include <QStringView>
#include <atomic>

namespace hc::index
{
    bool DocumentFormat(const QString& Extension);
    // ChildCpu100ns가 있으면 1회성 자식이 쓴 CPU(사용자 + 커널, 100 ns 단위)를 Job 계정에서 읽어 돌려준다(측정용).
    QString ExtractDocument(const QString& Extension, const QByteArray& Bytes, const std::atomic_bool& Stop, quint64* ChildCpu100ns = nullptr);
    int RunExtract(quintptr Section, quint32 InputSize, const QString& Extension);
}

namespace hc::index::content
{
    // 추출 입력 상한(원본 바이트)과 출력 상한(UTF-16 단위). 출력 상한 4 MB는 v1의 UTF-8 4 MB 버퍼와 같은 크기다.
    constexpr quint32 MaxExtractInput = 16u << 20;
    constexpr quint32 MaxExtractChars = 2u << 20;

    // 값은 워커와 주고받는 공유 메모리에 그대로 실리므로 바꾸지 않고 덧붙이기만 한다.
    enum class ExtractFormat : quint32
    {
        None = 0, Docx, Xlsx, Pptx, Hwpx, Hwp, Doc, Xls, Ppt, Pdf, Epub, Fb2,
        // RTF는 문서(office)가 아니라 텍스트 설정을 따르지만 \uN·\'hh를 풀어야 하므로 추출 워커가 읽는다.
        Rtf,
        // 시험 전용. HC_EXTRACT_TEST_HOOKS로 빌드하고 워커를 --test-hooks로 띄운 때만 동작하고, 그 밖에는 "미지원"이다.
        TestCrash = 0x7E01, TestHang, TestMemory,
    };

    enum class ExtractStatus : quint32 { Success = 0, Truncated, Failed };

    enum class ExtractFailure : quint32
    {
        None = 0,
        Encrypted,      // 암호·DRM·배포용 문서
        Corrupt,        // 구조가 깨짐
        Unsupported,    // 형식 변종을 지원하지 않음(Word 6/95, BIFF5, ZIP64 …)
        Timeout,        // 감독이 잰 문서당 제한 시간 초과
        Crash,          // 워커가 응답 없이 끝남
        MemoryLimit,    // Job 메모리 한도
        Cancelled,      // 호출자가 취소
        TooLarge,       // 입력 상한·항목 수 상한 초과
        Unavailable,    // 워커를 띄우지 못함(실행 파일 없음 등) — 문서 탓이 아니므로 실패 목록에 올리지 않는다
    };

    struct ExtractOutcome
    {
        ExtractStatus status_ = ExtractStatus::Failed;
        ExtractFailure failure_ = ExtractFailure::None;
        QString reason_;        // 짧은 ASCII 사유 코드(예: "doc-encrypted", "exit 0xC0000409")
        QString text_;          // 원문 텍스트(정규화 전). 실패면 비어 있다
        quint64 cpu100ns_ = 0;  // 이 문서에 쓴 워커 CPU(측정용, 시계 tick 단위로 거칠다)

        bool Ok() const { return status_ != ExtractStatus::Failed; }
        static ExtractOutcome Fail(ExtractFailure Failure, QString Reason)
        {
            ExtractOutcome Result;
            Result.failure_ = Failure;
            Result.reason_ = std::move(Reason);
            return Result;
        }
    };

    ExtractFormat FormatFromExtension(QStringView Extension);
    QStringView FormatExtension(ExtractFormat Format);
    QStringView FailureName(ExtractFailure Failure);

    // 상한이 있는 출력. 엔진(contentIndex.cpp)이 제어 문자가 섞인 본문을 통째로 버리므로 여기서 미리 걸러낸다:
    // \t·\n만 남기고 \r·\v·\f는 줄바꿈으로, 나머지 0x00–0x1F는 버린다. 짝 없는 서로게이트도 버린다.
    // 상한을 넘는 첫 글자가 들어오면 그 뒤로는 받지 않고 Truncated()가 참이 된다. 추출기는 Full()을 보고 일찍 멈춘다.
    class TextSink
    {
    public:
        explicit TextSink(qsizetype Limit);
        void Append(QStringView Text);
        void Append(char16_t Unit);
        void AppendLatin1(QByteArrayView Text);
        // 비어 있거나 이미 줄바꿈으로 끝나면 덧붙이지 않는다.
        void LineBreak();
        // 추출기가 상한이 아닌 다른 예산(압축 해제량 등)으로 멈췄을 때 잘림으로 표시한다.
        void MarkTruncated() { truncated_ = true; }
        bool Full() const { return truncated_; }
        bool Truncated() const { return truncated_; }
        qsizetype Size() const { return text_.size(); }
        QString Take();

    private:
        void push(char16_t Unit);

        QString text_;
        qsizetype limit_ = 0;
        char16_t high_ = 0;
        bool carriage_ = false;
        bool truncated_ = false;
    };

    // 신뢰할 수 없는 쪽(워커)이 돌려준 텍스트를 TextSink 규칙으로 다시 정리한다.
    QString SanitizeExtractedText(QStringView Text);

    // 현재 프로세스에서 바로 추출한다. 문서 파서는 신뢰할 수 없는 입력을 다루므로 제품 경로는 샌드박스 워커(ExtractSupervisor)
    // 안에서만 이 함수를 부른다. 시험은 결과 비교를 위해 직접 부르기도 한다.
    ExtractOutcome ExtractInProcess(QByteArrayView Bytes, ExtractFormat Format, quint32 MaxChars);
}
