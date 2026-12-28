#pragma once

#include "commonLibs/storage/storage.hpp"
#include <QDir>
#include <QFileInfo>
#include <QObject>
#include <QRegularExpression>
#include <QStringList>
#include <qt_windows.h>
#include <algorithm>
#include <optional>
#include <iterator>

namespace hc::ui
{
    enum class ErrorDomain { Application, Win32, HResult };
    enum class ErrorSeverity { Error, Information };
    enum class ErrorKind { Unknown, AccessDenied, NotFound, InUse, DiskFull, Cancelled, Timeout, Changed, InvalidInput, Unsupported, LimitExceeded, Unavailable };

    // Presentation only: never changes the operation's error, retry policy or outcome.
    struct ErrorPresentation
    {
        QString code_, description_, recovery_, operation_, path_, provider_, actionCode_;
        std::optional<storage::ErrorCategory> category_;
        bool retryable_ = false;
        ErrorDomain domain_ = ErrorDomain::Application;
        ErrorSeverity severity_ = ErrorSeverity::Error;
        ErrorKind kind_ = ErrorKind::Unknown;
        std::optional<quint32> nativeCode_;

        QString KindText() const
        {
            switch (kind_) {
            case ErrorKind::AccessDenied: return QObject::tr("접근 권한");
            case ErrorKind::NotFound: return QObject::tr("대상 없음");
            case ErrorKind::InUse: return QObject::tr("사용 중");
            case ErrorKind::DiskFull: return QObject::tr("저장 공간 부족");
            case ErrorKind::Cancelled: return QObject::tr("취소");
            case ErrorKind::Timeout: return QObject::tr("시간 초과");
            case ErrorKind::Changed: return QObject::tr("대상 변경");
            case ErrorKind::InvalidInput: return QObject::tr("잘못된 요청");
            case ErrorKind::Unsupported: return QObject::tr("지원하지 않는 작업");
            case ErrorKind::LimitExceeded: return QObject::tr("처리 한도 초과");
            case ErrorKind::Unavailable: return QObject::tr("사용 불가");
            default: return QObject::tr("기타 오류");
            }
        }
        QString Summary() const { return recovery_.isEmpty() ? description_ : description_ + '\n' + recovery_; }
        QString MessageWithCode() const
        {
            return code_.isEmpty() ? description_ : QObject::tr("오류: %1\n(%2)").arg(description_.simplified(), code_);
        }
        QString Details() const
        {
            if (code_.isEmpty()) return {};
            QStringList Lines{QObject::tr("오류 종류: %1").arg(KindText()), QObject::tr("오류 코드: %1").arg(code_)};
            if (nativeCode_) Lines << (domain_ == ErrorDomain::HResult
                ? QObject::tr("HRESULT: 0x%1").arg(*nativeCode_, 8, 16, QChar('0'))
                : QObject::tr("Windows 오류: %1").arg(*nativeCode_));
            if (!operation_.isEmpty()) Lines << QObject::tr("작업: %1").arg(operation_);
            if (!path_.isEmpty()) Lines << QObject::tr("대상: %1").arg(path_);
            if (!provider_.isEmpty()) Lines << QObject::tr("공급자: %1").arg(provider_);
            return Lines.join('\n');
        }
        QString Text() const { return code_.isEmpty() ? QString() : severity_ == ErrorSeverity::Information ? Summary() : Summary() + '\n' + Details(); }
    };

    namespace error_detail
    {
        inline ErrorKind Kind(storage::ErrorCategory Category)
        {
            using C = storage::ErrorCategory;
            switch (Category) {
            case C::AccessDenied: return ErrorKind::AccessDenied;
            case C::NotFound: return ErrorKind::NotFound;
            case C::Cancelled: return ErrorKind::Cancelled;
            case C::StaleRevision: return ErrorKind::Changed;
            case C::InvalidRequest: return ErrorKind::InvalidInput;
            case C::Unsupported: return ErrorKind::Unsupported;
            case C::BudgetExceeded: return ErrorKind::LimitExceeded;
            case C::Unavailable: return ErrorKind::Unavailable;
            default: return ErrorKind::Unknown;
            }
        }
        inline ErrorKind NativeKind(quint32 Code)
        {
            switch (Code) {
            case ERROR_ACCESS_DENIED: case ERROR_PRIVILEGE_NOT_HELD: return ErrorKind::AccessDenied;
            case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: return ErrorKind::NotFound;
            case ERROR_SHARING_VIOLATION: case ERROR_LOCK_VIOLATION: case ERROR_USER_MAPPED_FILE: return ErrorKind::InUse;
            case ERROR_DISK_FULL: case ERROR_HANDLE_DISK_FULL: return ErrorKind::DiskFull;
            case ERROR_CANCELLED: case ERROR_OPERATION_ABORTED: return ErrorKind::Cancelled;
            case ERROR_TIMEOUT: case WAIT_TIMEOUT: return ErrorKind::Timeout;
            case ERROR_INVALID_PARAMETER: case ERROR_INVALID_NAME: return ErrorKind::InvalidInput;
            case ERROR_NOT_SUPPORTED: return ErrorKind::Unsupported;
            case ERROR_FILENAME_EXCED_RANGE: case ERROR_BUFFER_OVERFLOW: return ErrorKind::LimitExceeded;
            case ERROR_FILE_INVALID: return ErrorKind::Changed;
            default: return ErrorKind::Unknown;
            }
        }
        inline void Defaults(ErrorPresentation& P)
        {
            switch (P.kind_) {
            case ErrorKind::AccessDenied:
                P.description_ = QObject::tr("대상에 접근할 권한이 없습니다."); P.recovery_ = QObject::tr("파일과 폴더의 접근 권한을 확인하세요."); break;
            case ErrorKind::NotFound:
                P.description_ = QObject::tr("파일 또는 폴더를 찾을 수 없습니다."); P.recovery_ = QObject::tr("대상이 이동하거나 삭제되었는지 확인하세요."); break;
            case ErrorKind::InUse:
                P.description_ = QObject::tr("다른 프로그램에서 대상을 사용하고 있습니다."); P.recovery_ = QObject::tr("사용 중인 파일을 닫은 뒤 다시 시도하세요."); break;
            case ErrorKind::DiskFull:
                P.description_ = QObject::tr("저장 공간이 부족합니다."); P.recovery_ = QObject::tr("대상 드라이브의 여유 공간을 확보하세요."); break;
            case ErrorKind::Cancelled: P.description_ = QObject::tr("작업을 취소했습니다."); break;
            case ErrorKind::Timeout:
                P.description_ = QObject::tr("작업 응답 시간이 초과되었습니다."); P.recovery_ = QObject::tr("연결 상태와 작업 결과를 확인하세요."); break;
            case ErrorKind::Changed:
                P.description_ = QObject::tr("작업을 시작한 뒤 대상이 변경되었습니다."); P.recovery_ = QObject::tr("목록을 새로 고치고 현재 파일 상태를 확인하세요."); break;
            case ErrorKind::InvalidInput: P.description_ = QObject::tr("요청한 작업의 입력이 올바르지 않습니다."); P.recovery_ = QObject::tr("이름과 경로, 작업 옵션을 확인하세요."); break;
            case ErrorKind::Unsupported: P.description_ = QObject::tr("이 대상에서는 요청한 작업을 지원하지 않습니다."); break;
            case ErrorKind::LimitExceeded: P.description_ = QObject::tr("작업이 지원하는 크기 또는 경로 한도를 초과했습니다."); P.recovery_ = QObject::tr("대상 범위와 경로 길이를 확인하세요."); break;
            case ErrorKind::Unavailable: P.description_ = QObject::tr("요청한 대상이나 서비스를 사용할 수 없습니다."); break;
            default: P.description_ = QObject::tr("요청한 작업을 완료하지 못했습니다."); P.recovery_ = QObject::tr("아래 오류 코드와 대상 정보를 확인하세요."); break;
            }
        }
        inline void Native(ErrorPresentation& P, quint32 Code, ErrorDomain Domain)
        {
            P.nativeCode_ = Code; P.domain_ = Domain;
            const auto WinCode = Domain == ErrorDomain::Win32 ? std::optional<quint32>(Code)
                : (Code & 0xffff0000u) == 0x80070000u ? std::optional<quint32>(Code & 0xffffu) : std::nullopt;
            if (WinCode) { const auto K = NativeKind(*WinCode); if (K != ErrorKind::Unknown) P.kind_ = K; }
            Defaults(P);
            const auto Previous = GetLastError(); wchar_t Message[4096]{};
            const auto Count = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                nullptr, WinCode.value_or(Code), 0, Message, DWORD(std::size(Message)), nullptr);
            SetLastError(Previous);
            if (Count) P.description_ = QString::fromWCharArray(Message, Count).trimmed();
        }
        inline bool ParseNative(ErrorPresentation& P, const QString& Code)
        {
            // Only documented native encodings. Plugin result codes and arbitrary
            // numeric suffixes are NOT Win32 error codes.
            static const QRegularExpression Win("^(?:win32:|(?:elevation|directory)-[a-z-]+:)([0-9]+)$");
            static const QRegularExpression Hr("^(?:hresult:|native-recycle-[a-z-]+-failed-)(0[xX][0-9a-fA-F]+|[0-9]+)$");
            static const QRegularExpression Rename(QStringLiteral("^rename-failed: Windows ([0-9]+) · (.+)$"));
            auto Match = Win.match(Code); auto Domain = ErrorDomain::Win32;
            if (!Match.hasMatch()) { Match = Hr.match(Code); Domain = ErrorDomain::HResult; }
            if (!Match.hasMatch()) { Match = Rename.match(Code); Domain = ErrorDomain::Win32; if (Match.hasMatch() && P.path_.isEmpty()) P.path_ = Match.captured(2); }
            if (!Match.hasMatch()) return false;
            const auto Number = Match.captured(1); bool Valid = false;
            const auto Value = Number.toULongLong(&Valid, Number.startsWith("0x", Qt::CaseInsensitive) ? 16 : 10);
            if (!Valid || Value > 0xffffffffULL) return false;
            Native(P, quint32(Value), Domain); return true;
        }
    }

    inline ErrorPresentation DescribeError(const QString& Code, storage::ErrorCategory Category = storage::ErrorCategory::Internal,
        const QString& Operation = {}, const QString& Path = {})
    {
        ErrorPresentation P; P.code_ = Code; P.kind_ = error_detail::Kind(Category); P.operation_ = Operation; P.path_ = Path;
        if (Code.isEmpty()) return P;
        auto NativeCode = Code;
        for (const auto* Prefix : {"delete-failure:", "file-in-use:", "automatic-name-failed:"})
            if (NativeCode.startsWith(QLatin1StringView(Prefix))) { NativeCode = NativeCode.mid(qstrlen(Prefix)); break; }
        if (!error_detail::ParseNative(P, NativeCode)) error_detail::Defaults(P);
        const auto Set = [&](ErrorKind Kind, const QString& Description, const QString& Recovery = {}) {
            P.kind_ = Kind; P.description_ = Description; P.recovery_ = Recovery;
        };
        // Stable product identifiers have explicit explanations; originals remain
        // in code_ for diagnostics, journals, scripts and support.
        if (Code == "host-wfx-exists") Set(ErrorKind::Changed, QObject::tr("대상에 같은 이름의 파일이 있습니다."));
        else if (Code == "host-wfx-not-found") Set(ErrorKind::NotFound, QObject::tr("원본 파일을 찾을 수 없습니다."));
        else if (Code == "host-wfx-read-error") Set(ErrorKind::Unavailable, QObject::tr("플러그인이 원본 파일을 읽지 못했습니다."));
        else if (Code == "host-wfx-write-error") Set(ErrorKind::Unavailable, QObject::tr("플러그인이 대상 파일에 쓰지 못했습니다."));
        else if (Code == "host-wfx-cancelled") Set(ErrorKind::Cancelled, QObject::tr("전송을 취소했습니다."));
        else if (Code == "host-wfx-unsupported") Set(ErrorKind::Unsupported, QObject::tr("플러그인이 이 전송 방식을 지원하지 않습니다."));
        else if (Code == "host-wfx-resume-allowed") Set(ErrorKind::Changed, QObject::tr("받다 만 파일을 이어받을 수 있습니다."));
        else if (Code == "host-wfx-ansi-path" || Code == "host-wfx-ansi-name")
            Set(ErrorKind::InvalidInput, QObject::tr("경로가 너무 길거나 이 플러그인에서 사용할 수 없는 문자가 있습니다."));
        else if (Code == "wfx-interaction-required") Set(ErrorKind::AccessDenied, QObject::tr("플러그인의 질문에 답하려면 직접 연결하세요."));
        else if (Code == "wfx-preserved-stage") Set(ErrorKind::Changed, QObject::tr("받은 파일을 작업 폴더에 남겼습니다."));
        else if (Code == "git-read-only") Set(ErrorKind::Unsupported, QObject::tr("커밋 폴더는 읽기 전용입니다."));
        else if (Code == "git-copy-source-unavailable")
            Set(ErrorKind::Unavailable, QObject::tr("저장소에서 선택한 커밋 내용을 읽을 수 없습니다."), QObject::tr("저장소 위치와 신뢰 설정을 확인하십시오."));
        else if (Code == "git-lfs-disabled")
            Set(ErrorKind::Unavailable, QObject::tr("Git LFS가 없어 LFS 파일을 변환해서 꺼낼 수 없습니다."),
                QObject::tr("설정 › 도구 › Git에서 ‘내려받지 않음’을 바꾸거나, 꺼낼 내용을 ‘커밋에 저장된 그대로’로 고르십시오."));
        else if (Code == "git-lfs-download-failed")
            Set(ErrorKind::Unavailable, QObject::tr("Git LFS를 내려받거나 준비하지 못했습니다."), QObject::tr("Git 설정에서 다시 시도하십시오."));
        else if (Code == "7zip-format-read-only")
            Set(ErrorKind::Unsupported, QObject::tr("이 형식의 압축 파일 안은 바꿀 수 없습니다."), QObject::tr("압축을 푼 뒤 7z나 ZIP으로 다시 압축하세요."));
        else if (Code == "remote-archive-read-only")
            Set(ErrorKind::Unsupported, QObject::tr("원격 압축 파일 안은 바꿀 수 없습니다."), QObject::tr("압축을 푼 뒤 바꾸세요."));
        else if (Code == "peer.scope")
            Set(ErrorKind::AccessDenied, QObject::tr("그 PC에서 허용한 폴더 밖이거나 허용하지 않은 작업입니다."), QObject::tr("그 PC의 연결 설정에서 허용한 폴더와 권한을 확인하세요."));
        else if (Code == "peer.job-too-many")
            Set(ErrorKind::LimitExceeded, QObject::tr("다른 PC에서 실행하는 작업은 한 번에 16,384개까지 고를 수 있습니다."), QObject::tr("나누어 선택한 뒤 다시 실행하세요."));
        else if (Code == "peer.job-missing")
            Set(ErrorKind::NotFound, QObject::tr("그 PC에 이 작업의 기록이 없어 결과를 확인할 수 없습니다."), QObject::tr("대상 폴더를 열어 결과를 확인하세요. 자동으로 다시 실행하지 않습니다."));
        else if (Code == "peer.stage-missing")
            Set(ErrorKind::NotFound, QObject::tr("연결이 오래 끊겨 그 PC가 받던 파일을 지웠습니다. 압축 파일은 바뀌지 않았습니다."), QObject::tr("다시 연결한 뒤 처음부터 실행하세요."));
        else if (Code == "peer.move-source-kept")
            Set(ErrorKind::Unavailable, QObject::tr("압축 파일에는 추가했지만 도중에 HC가 종료되어 원본을 지우지 못했습니다."), QObject::tr("압축 파일을 확인한 뒤 원본을 직접 지우세요."));
        else if (Code == "peer.archive-nested")
            Set(ErrorKind::Unsupported, QObject::tr("다른 PC에서는 압축 파일 안에 든 압축 파일에 추가하거나 옮길 수 없습니다."), QObject::tr("안쪽 압축 파일을 먼저 밖으로 꺼내세요."));
        else if (Code == "save.publication-unconfirmed")
            Set(ErrorKind::Unavailable, QObject::tr("작업 도중 그 PC의 HyperCommander가 종료되어 결과를 확인할 수 없습니다."), QObject::tr("대상 폴더를 열어 결과를 확인하세요. 자동으로 다시 실행하지 않습니다."));
        else if (Code == "admin.required")
            Set(ErrorKind::AccessDenied, QObject::tr("그 PC의 관리자 권한이 필요합니다."), QObject::tr("그 PC에서 직접 실행하거나 이 항목을 건너뛰세요."));
        else if (Code == "peer.lost" || Code == "peer.offline")
            Set(ErrorKind::Unavailable, QObject::tr("다른 PC와 연결이 끊겼습니다."), QObject::tr("다시 연결한 뒤 시도하세요."));
        else if (Code == "peer.updating")
            Set(ErrorKind::Unavailable, QObject::tr("그 PC의 HyperCommander를 업데이트하고 있습니다."), QObject::tr("업데이트가 끝나면 다시 연결합니다."));
        else if (Code == "file.missing") Set(ErrorKind::NotFound, QObject::tr("그 PC에서 파일이나 폴더를 찾을 수 없습니다."), QObject::tr("목록을 새로 고친 뒤 다시 시도하세요."));
        else if (Code == "file.readonly") Set(ErrorKind::AccessDenied, QObject::tr("읽기 전용 파일이거나 쓰기가 금지된 위치입니다."), QObject::tr("파일 속성과 위치를 확인하세요."));
        else if (Code == "file.locked") Set(ErrorKind::InUse, QObject::tr("그 PC의 다른 프로그램이 파일을 사용하고 있습니다."), QObject::tr("파일을 닫은 뒤 다시 시도하세요."));
        else if (Code == "file.exists") Set(ErrorKind::Changed, QObject::tr("같은 이름의 파일이나 폴더가 이미 있습니다."), QObject::tr("다른 이름을 지정하세요."));
        else if (Code == "file.full") Set(ErrorKind::DiskFull, QObject::tr("그 PC의 디스크 공간이 부족합니다."), QObject::tr("공간을 확보한 뒤 다시 시도하세요."));
        else if (Code == "file.failed") Set(ErrorKind::Unavailable, QObject::tr("그 PC에서 파일 작업을 마치지 못했습니다."), QObject::tr("그 PC의 파일과 디스크 상태를 확인한 뒤 다시 시도하세요."));
        else if (Code == "tag-disabled")
            Set(ErrorKind::Unavailable, QObject::tr("태그 읽기가 꺼져 있습니다."), QObject::tr("설정의 실험실에서 태그 플러그인을 켜세요."));
        else if (Code == "rule-out-of-scope" || Code == "rule-approval")
            Set(ErrorKind::AccessDenied, QObject::tr("승인한 폴더나 동작 범위를 확인하고 규칙을 다시 승인하세요."));
        else if (Code == "rule-stale" || Code == "rule-expired")
            Set(ErrorKind::Changed, QObject::tr("승인 기간이 끝났거나 파일이 바뀌었습니다. 해당 항목을 다시 확인하세요."));
        else if (Code == "rule-conflict" || Code == "rule-no-trash")
            Set(ErrorKind::Unavailable, QObject::tr("이름이 겹치거나 휴지통을 사용할 수 없어 원본을 유지했습니다."));
        else if (Code == "rule-sequence" || Code == "rule-unsealed" || Code == "rule-no-session")
            Set(ErrorKind::InvalidInput, QObject::tr("계획을 완성하지 못했습니다. 시뮬레이션을 다시 실행하세요."));
        else if (Code == "tag-write-wma-artist")
            Set(ErrorKind::InvalidInput, QObject::tr("WMA 는 아티스트를 하나만 저장합니다."), QObject::tr("하나로 입력하거나 '; ' 로 이어 쓰십시오."));
        else if (Code == "tag-write-cover-side")
            Set(ErrorKind::InvalidInput, QObject::tr("APE와 WV는 앞표지와 뒤표지를 한 장씩 저장합니다."), QObject::tr("같은 종류의 표지를 교체하세요."));
        else if (Code == "tag-xmp-missing" || Code == "tag-exiftool-missing" || Code == "tag-write-padding-or-tool-required")
            Set(ErrorKind::Unavailable, Code == "tag-xmp-missing" ? QObject::tr("내장 XMP Toolkit을 확인할 수 없습니다.") :
                QObject::tr("내장 ExifTool을 확인할 수 없습니다."), QObject::tr("태그 관리의 형식 · 엔진에서 확인 결과를 살펴보세요."));
        else if (Code == "tag-write-verify" || Code == "tag-write-payload")
            Set(ErrorKind::Changed, QObject::tr("기록한 태그 또는 미디어 본문이 예상과 다릅니다."), QObject::tr("저장 결과를 확인한 뒤 다시 시도하세요."));
        else if (Code == "tag-invalid" || Code == "tag-type" || Code == "tag-result")
            Set(ErrorKind::InvalidInput, QObject::tr("태그 데이터의 형식이 올바르지 않습니다."));
        else if (Code == "tag-limit" || Code == "tag-budget")
            Set(ErrorKind::LimitExceeded, QObject::tr("태그를 읽는 데 필요한 데이터가 허용 범위를 넘었습니다."));
        else if (Code == "tag-read-timeout")
            Set(ErrorKind::Timeout, QObject::tr("태그 읽기 제한 시간을 넘었습니다."), QObject::tr("저장 장치의 연결을 확인하고 다시 시도하세요."));
        else if (Code == "tag-host-crash" || Code == "tag-exception")
            Set(ErrorKind::Unavailable, QObject::tr("태그 읽기 프로세스가 중단되었습니다."));
        else if (Code == "tag-version" || Code == "tag-package")
            Set(ErrorKind::Unavailable, QObject::tr("태그 플러그인을 사용할 수 없습니다."), QObject::tr("프로그램과 함께 배포된 태그 플러그인의 버전을 확인하세요."));
        else if (Code.startsWith("tag-cache-"))
            Set(ErrorKind::Unavailable, QObject::tr("태그 캐시를 관리할 수 없습니다."), QObject::tr("설정 폴더의 권한과 여유 공간을 확인하고 다시 시도하세요."));
        else if (Code == "tag-changed")
            Set(ErrorKind::Changed, QObject::tr("태그를 읽는 동안 파일이 바뀌었습니다."), QObject::tr("목록을 새로 고치세요."));
        else if (Code == "tag-denied")
            Set(ErrorKind::AccessDenied, QObject::tr("태그를 읽을 권한이 없습니다."));
        else if (Code == "tag-open" || Code == "tag-sidecar")
            Set(ErrorKind::Unavailable, QObject::tr("태그를 읽을 파일을 열 수 없습니다."));
        else if (Code == "tag-cancelled")
            Set(ErrorKind::Cancelled, QObject::tr("태그 읽기를 취소했습니다."));
        else if (Code == "recycle-destination")
            Set(ErrorKind::Unsupported, QObject::tr("휴지통 안에는 복사하거나 새로 만들 수 없습니다. Windows 휴지통은 이동만 받습니다."), QObject::tr("파일은 바뀌지 않았습니다."));
        else if (Code == "recycle-item-locked" || Code == "recycle-write-denied")
            Set(ErrorKind::Unsupported, QObject::tr("휴지통에 있는 항목은 바꿀 수 없습니다."), QObject::tr("먼저 원래 위치로 복원하세요."));
        else if (Code == "tag-format")
            Set(ErrorKind::Unsupported, QObject::tr("태그 읽기를 지원하지 않는 형식입니다."));
        else if (Code == "photoshop-composite-absent")
            Set(ErrorKind::Unsupported, QObject::tr("PSD·PSB 파일에 합성 이미지가 저장되어 있지 않습니다."));
        else if (Code == "hc-index-scope-unavailable")
            Set(ErrorKind::Unavailable, QObject::tr("이 폴더를 검색할 수 있는 HC 색인이 없습니다."), QObject::tr("파일 색인 설정에서 해당 볼륨의 색인 상태를 확인하세요."));
        else if (Code == "hc-index-disconnected")
            Set(ErrorKind::Unavailable, QObject::tr("HC 색인기에 연결할 수 없습니다."), QObject::tr("색인기 실행 상태를 확인하세요."));
        else if (Code == "hc-index-query-failed")
            Set(ErrorKind::Unavailable, QObject::tr("HC 색인기의 검색 응답을 읽지 못했습니다."), QObject::tr("검색을 다시 실행하세요."));
        else if (Code == "photoshop-composite-zip")
            Set(ErrorKind::Unsupported, QObject::tr("이 PSD·PSB 합성 이미지는 ZIP 압축을 사용합니다. 비압축 또는 RLE 합성 이미지를 지원합니다."));
        else if (Code == "job-journal-busy" || Code == "archive-create-settings-lock" || Code == "archive-create-settings-lock-wait")
            Set(ErrorKind::InUse, QObject::tr("다른 작업이 기록 또는 설정을 사용하고 있습니다."), QObject::tr("진행 중인 작업이 끝난 뒤 다시 시도하세요."));
        else if (Code == "job-journal-remove" || Code == "job-outcomes-remove" || Code == "job-writes-remove")
            Set(ErrorKind::Unavailable, QObject::tr("작업 이력 파일을 삭제하지 못했습니다."), QObject::tr("이력 폴더의 접근 권한과 파일 사용 상태를 확인하세요."));
        else if (Code == "zipx-volume-collision" || Code == "zipx-volume-changed" || Code == "zipx-volume-busy")
            Set(ErrorKind::InUse, QObject::tr("ZIPX 분할 파일이 이미 있거나 다른 작업에서 변경되었습니다."), QObject::tr("모든 조각을 확인하고 다른 이름으로 다시 시도하세요."));
        else if (Code == "zipx-recovery-required")
            Set(ErrorKind::Unavailable, QObject::tr("분할 ZIPX 교체를 복구할 수 없습니다."), QObject::tr("대상 폴더의 압축 파일과 .hc-zipx 복구 파일을 보존하세요."));
        else if (Code == "zipx-encrypted-directory-unsupported")
            Set(ErrorKind::Unsupported, QObject::tr("파일 목록이 암호화된 ZIPX는 지원하지 않습니다."));
        else if (Code == "archive-create-invalid-protection" || Code == "archive-create-security-verification")
            Set(ErrorKind::Unavailable, QObject::tr("플러그인의 압축 형식 또는 암호화 결과를 검증할 수 없습니다."), QObject::tr("생성 지원을 다시 확인하거나 내장 7-Zip을 선택하세요."));
        else if (Code == "archive-create-invalid-password")
            Set(ErrorKind::InvalidInput, QObject::tr("비밀번호 길이와 허용 문자를 확인하세요."));
        else if (Code == "archive-create-sfx-method")
            Set(ErrorKind::InvalidInput, QObject::tr("자동 풀림 파일은 7z의 LZMA2, LZMA, PPMd, 저장 방식만 지원합니다."));
        else if (Code == "archive-create-sfx-module" || Code == "archive-create-sfx-write")
            Set(ErrorKind::Unavailable, QObject::tr("자동 풀림 파일을 만들거나 검증할 수 없습니다."), QObject::tr("저장 공간과 설치 파일을 확인하세요."));
        else if (Code == "archive-create-output-inside-input")
            Set(ErrorKind::InvalidInput, QObject::tr("압축 파일의 저장 위치가 압축할 폴더 안에 있습니다."), QObject::tr("압축 대상 폴더 밖의 저장 위치를 선택하세요."));
        else if (Code == "archive-create-sources-kept-incomplete")
            Set(ErrorKind::Unavailable, QObject::tr("건너뛴 입력 또는 출력이 있어 원본을 모두 유지했습니다."));
        else if (Code == "archive-create-source-removal-unavailable")
            Set(ErrorKind::InvalidInput, QObject::tr("원본 삭제를 사용하려면 파일 시스템 항목을 선택하고, 폴더는 구조를 보존해 하위 폴더까지 압축하세요."));
        else if (Code == "archive-create-published-file-unpinned")
            Set(ErrorKind::Unavailable, QObject::tr("저장한 파일을 삭제 작업 중 보호할 수 없어 원본을 유지했습니다."));
        else if (Code == "invalid-extract-request") Set(ErrorKind::InvalidInput, QObject::tr("압축 해제 요청의 대상이나 저장 위치가 올바르지 않습니다."));
        else if (Code == "destination-inside-source")
            Set(ErrorKind::InvalidInput, QObject::tr("대상 위치가 원본 안에 있습니다."), QObject::tr("원본 밖의 대상 위치를 선택하세요."));
        else if (Code == "plugin-review-required" || Code == "plugin-execution-not-approved")
            Set(ErrorKind::AccessDenied, QObject::tr("이 플러그인의 실행이 승인되지 않았습니다."), QObject::tr("플러그인 설정에서 파일과 권한을 검사하고 승인하세요."));
        else if (Code == "plugin-permission-denied")
            Set(ErrorKind::AccessDenied, QObject::tr("플러그인에 필요한 권한이 승인되지 않았습니다."), QObject::tr("플러그인 설정의 승인 권한을 확인하세요."));
        else if (Code == "plugin-host-capability")
            Set(ErrorKind::Unsupported, QObject::tr("현재 호스트에서 이 플러그인의 형식 또는 기능을 지원하지 않습니다."));
        else if (Code == "reparse-entry-denied") Set(ErrorKind::Unsupported, QObject::tr("이 작업에서는 해당 링크 또는 재분석 지점을 지원하지 않습니다."));
        else if (Code == "revision-changed" || Code == "SaveRecoveryPreviewChanged")
            Set(ErrorKind::Changed, QObject::tr("확인 이후 파일 또는 복구 기록이 변경되었습니다."), QObject::tr("목록이나 기록을 다시 읽고 현재 상태를 확인하세요."));
        else if (Code.startsWith("elevation-outcome-unknown"))
            Set(ErrorKind::Unavailable, QObject::tr("도우미와 연결이 끊겨 변경 결과를 확정하지 못했습니다."), QObject::tr("대상·원본과 작업 기록을 확인하세요. 자동 재실행하지 않습니다."));
        else if (Code == "elevation-cleanup-pending")
            Set(ErrorKind::Unavailable, QObject::tr("도우미의 임시 파일 정리 완료를 아직 확인하지 못했습니다."), QObject::tr("작업 기록과 보존 파일을 확인하세요."));
        else if (Code.startsWith("security-status-save-failed"))
            Set(ErrorKind::Unavailable, QObject::tr("보안 작업 결과 기록을 저장하지 못했습니다."), QObject::tr("원래 권한 백업은 유지됩니다. 현재 권한과 복구 결과를 확인하세요."));
        else if (Code.startsWith("permission-history-save-failed"))
            Set(ErrorKind::Unavailable, QObject::tr("권한 작업은 처리했지만 요청 이력을 저장하지 못했습니다."), QObject::tr("작업 결과와 보안 백업을 확인하세요."));
        else if (Code == "write-recovery-original-missing") Set(ErrorKind::NotFound, QObject::tr("원본 위치와 백업을 찾을 수 없습니다."), QObject::tr("보존된 파일을 확인하세요."));
        else if (Code == "destination-added-hidden-attribute" || Code == "destination-attributes-mismatch")
            Set(ErrorKind::Changed, QObject::tr("파일 내용은 복사되었지만 대상의 파일 속성이 원본과 다릅니다."), QObject::tr("대상의 속성 지원 및 정책을 확인하세요. 이동 작업의 원본은 유지됩니다."));
        else if (Code == "recovery-committed-checkpoints") P.description_ = QObject::tr("중단 전 목적지 저장 완료 기록(건):");
        else if (Code == "recovery-artifact-preserved") P.description_ = QObject::tr("확인을 위해 보존한 파일:");
        else if (Code == "conflict-destination-preserved") P.description_ = QObject::tr("이름을 변경하여 보관한 기존 대상 파일:");
        if (Code == "recovery-committed-checkpoints" || Code == "recovery-artifact-preserved" || Code == "conflict-destination-preserved") { P.recovery_.clear(); P.severity_ = ErrorSeverity::Information; }
        if (Code.startsWith("automatic-name-failed:"))
            P.recovery_ = QObject::tr("자동 이름 변경을 완료하지 못해 해당 항목을 중단했습니다. 기존 대상을 덮어쓰지 않습니다.");
        return P;
    }
    inline ErrorPresentation DescribeError(const storage::Error& Error, const QString& Operation = {}, const QString& Path = {})
    {
        auto P = DescribeError(QString::fromStdString(Error.code_), Error.category_, Operation,
            Path.isEmpty() ? QString::fromStdString(Error.nativePath_) : Path);
        P.provider_ = QString::fromStdString(Error.provider_.value_);
        P.category_ = Error.category_; P.retryable_ = Error.retryable_; P.actionCode_ = QString::fromStdString(Error.userAction_);
        return P;
    }
    // Document advice uses the same structured result; native errors always
    // retain their Windows classification and description.
    inline ErrorPresentation DescribeDocumentError(const QString& Code)
    {
        auto P = DescribeError(Code);
        if (P.domain_ != ErrorDomain::Application || Code.isEmpty()) return P;
        const auto Explain = [&](ErrorKind Kind, const QString &Text) {
            P.kind_ = Kind;
            P.description_ = Text;
            P.recovery_.clear();
            return P;
        };
        if (Code == "host.changed") return Explain(ErrorKind::AccessDenied, QObject::tr("서버의 지문이 바뀌어 연결하지 않았습니다. 서버 관리자에게 확인하세요."));
        if (Code.startsWith("profile.")) return Explain(ErrorKind::NotFound, QObject::tr("저장한 연결을 찾을 수 없습니다. 연결 설정을 확인하세요."));
        if (Code.startsWith("auth.")) return Explain(ErrorKind::AccessDenied, QObject::tr("로그인하지 못했습니다. 사용자 이름과 인증 방법을 확인하세요."));
        if (Code == "link.timeout") return Explain(ErrorKind::Timeout, QObject::tr("연결 시간이 초과되었습니다. 다시 시도하세요."));
        if (Code.startsWith("link.")) return Explain(ErrorKind::Unavailable, QObject::tr("연결이 끊겼습니다. 네트워크를 확인하고 다시 시도하세요."));
        if (Code.startsWith("broker.")) return Explain(ErrorKind::Unavailable, QObject::tr("연결 중개자와 통신하지 못했습니다. 다시 연결하세요."));
        if (Code == "name.invalid") return Explain(ErrorKind::InvalidInput, QObject::tr("사용할 수 없는 이름입니다. 다른 이름을 입력하세요."));
        if (Code == "permission.unsupported") return Explain(ErrorKind::Unsupported, QObject::tr("이 위치에서 지원하지 않는 작업입니다."));
        if (Code.startsWith("permission.")) return Explain(ErrorKind::AccessDenied, QObject::tr("이 작업을 할 권한이 없습니다. 파일과 폴더의 권한을 확인하세요."));
        if (Code == "save.changed" || Code == "view.changed") return Explain(ErrorKind::Changed, QObject::tr("원본 파일이 바뀌었습니다. 다시 읽고 변경 내용을 확인하세요."));
        if (Code.startsWith("save.")) return Explain(ErrorKind::Unavailable, QObject::tr("저장하지 못했습니다. 남은 공간과 파일 권한을 확인하세요."));
        if (Code == "stream.stale") return Explain(ErrorKind::Unavailable, QObject::tr("파일 연결이 만료되었습니다. 다시 연결하세요."));
        if (Code.startsWith("view.")) return Explain(ErrorKind::Unavailable, QObject::tr("요청한 부분을 읽지 못했습니다. 파일을 다시 여세요."));
        if(Code=="document-save-target-busy") {P.description_=QObject::tr("현재 저장을 마친 뒤 다른 대상에 저장하십시오.");P.recovery_.clear();return P;}
        if(Code=="document-save-worker-failed") {P.description_=QObject::tr("저장을 완료하지 못했습니다. 편집 내용은 유지됩니다. 다시 저장하거나 다른 이름으로 저장하십시오.");P.recovery_.clear();return P;}
        if(Code.startsWith("epubcheck-")) {P.description_=QObject::tr("EPUBCheck를 통과하지 못했습니다. 기본 검사·EPUBCheck 진단과 설정의 Java·JAR 경로를 확인한 뒤 다시 저장하십시오.");P.recovery_.clear();return P;}
        // 열기 실패(보기를 만들지 못함 · 글자 해석 실패): 원인을 사람이 읽는 문장으로(코드는 세부 정보 · 상태 줄 자세히).
        if (Code == "document-view-load" || Code.startsWith("document-decode"))
            { P.kind_ = ErrorKind::InvalidInput; P.description_ = QObject::tr("파일 내용을 읽지 못했습니다. 파일이 손상되었거나 형식이 다를 수 있습니다."); P.recovery_.clear(); return P; }
        if (Code.contains("external") || Code.contains("stale") || Code.contains("changed"))
            { P.kind_ = ErrorKind::Changed; P.description_ = QObject::tr("원본이 변경되었습니다. 다시 읽거나 다른 이름으로 저장하십시오."); P.recovery_.clear(); return P; }
        if (Code.contains("cancel")) { P.kind_ = ErrorKind::Cancelled; P.description_ = QObject::tr("작업을 취소했습니다."); P.recovery_.clear(); return P; }
        if (Code.contains("missing") || Code.contains("not-found")) { P.kind_ = ErrorKind::NotFound; P.description_ = QObject::tr("파일을 찾을 수 없습니다."); P.recovery_.clear(); return P; }
        if (Code.contains("denied") || Code.contains("access")) { P.kind_ = ErrorKind::AccessDenied; P.description_ = QObject::tr("파일에 접근할 권한이 없습니다."); P.recovery_.clear(); return P; }
        if (Code == "document-text-too-large") { P.kind_ = ErrorKind::LimitExceeded; P.description_ = QObject::tr("텍스트로 열 수 있는 크기를 넘었습니다."); P.recovery_.clear(); return P; }
        if (Code == "document-text-partial") { P.kind_ = ErrorKind::Unsupported; P.description_ = QObject::tr("파일의 일부만 보여 주고 있어 저장하거나 변환할 수 없습니다."); P.recovery_ = QObject::tr("전체를 연 뒤 다시 시도하세요."); return P; }
        if (Code == "document-scratch-space") { P.kind_ = ErrorKind::DiskFull; P.description_ = QObject::tr("임시 폴더가 있는 드라이브의 공간이 부족합니다."); P.recovery_ = QObject::tr("공간을 확보한 뒤 다시 여세요."); return P; }
        if (Code.contains("budget") || Code.contains("byte-limit")) { P.kind_ = ErrorKind::LimitExceeded; P.description_ = QObject::tr("텍스트는 16 MiB, 문서 입력은 64 MiB 이하를 지원합니다."); P.recovery_.clear(); return P; }
        if (Code.contains("utf8") || Code.contains("eol")) { P.kind_ = ErrorKind::InvalidInput; P.description_ = QObject::tr("문자의 인코딩과 파일 형식을 확인하십시오."); P.recovery_.clear(); return P; }
        if (Code == "document-recovery-off") { P.kind_ = ErrorKind::Unavailable; P.description_ = QObject::tr("복구 사본을 쓰지 못해 이 문서의 복구가 꺼져 있습니다. 잠시 후 자동으로 다시 시도합니다."); P.recovery_ = QObject::tr("저장 공간을 확인하거나 문서를 저장하세요."); return P; }
        if (Code == "document-recovery-original-lost") { P.kind_ = ErrorKind::Unavailable; P.description_ = QObject::tr("복구 사본을 다 쓰기 전에 중단되었고 원본 파일도 바뀌어 내용을 되살릴 수 없습니다."); P.recovery_.clear(); return P; }
        if (Code == "document-recovery-damaged") { P.kind_ = ErrorKind::Unavailable; P.description_ = QObject::tr("복구 사본이 손상되어 내용을 되살릴 수 없습니다."); P.recovery_.clear(); return P; }
        if (Code == "document-recovery-scratch") { P.kind_ = ErrorKind::DiskFull; P.description_ = QObject::tr("복구한 내용을 임시 폴더에 쓰지 못했습니다."); P.recovery_ = QObject::tr("임시 폴더가 있는 드라이브의 공간을 확보한 뒤 다시 여세요."); return P; }
        if (Code.contains("recovery")) { P.kind_ = ErrorKind::Unavailable; P.description_ = QObject::tr("복구 사본 작업에 실패했습니다. 기존 사본을 유지합니다."); P.recovery_.clear(); return P; }
        if (Code.contains("original-save")) { P.kind_ = ErrorKind::Unsupported; P.description_ = QObject::tr("원본 저장 연결이 없습니다. 다른 이름으로 저장하십시오."); P.recovery_.clear(); return P; }
        if (Code.contains("cleanup")) { P.kind_ = ErrorKind::Unavailable; P.description_ = QObject::tr("저장은 완료했으며 정리 작업을 다시 확인해야 합니다."); P.recovery_.clear(); return P; }
        return P;
    }
    inline ErrorPresentation DescribeWin32Error(quint32 Code, const QString& Operation = {}, const QString& Path = {})
    { return DescribeError(QStringLiteral("win32:%1").arg(Code), storage::ErrorCategory::Internal, Operation, Path); }
    inline ErrorPresentation DescribeHResult(quint32 Code, const QString& Operation = {}, const QString& Path = {})
    { return DescribeError(QStringLiteral("hresult:0x%1").arg(Code, 8, 16, QChar('0')), storage::ErrorCategory::Internal, Operation, Path); }
    inline QString ErrorText(const storage::Error& Error) { return DescribeError(Error).Text(); }
    inline QString ErrorText(const QString& Code) { return DescribeError(Code).Text(); }
    inline QString ErrorText(const std::string& Code) { return ErrorText(QString::fromStdString(Code)); }

    // ---------------------------------------------------------------- 오류 화면(Carbon 시안 errors-system · SPEC 11 · 결정 8)
    // 오류 종류(Win32 · HRESULT · storage 분류 · 제품 코드)를 사람이 읽는 한국어 다섯 칸으로 바꾸는 표는 여기 한 곳에 둔다:
    // 무엇이(title_) · 왜(description_ + hint_) · 영향(impact_) · 세부 정보(summary_ = 접힌 줄의 코드, details_ = 펼침 · 복사).
    // 코드와 원문(OS 메시지 · 영어)은 세부 정보에만 넣는다. 다음 행동(단추)은 화면마다 이미 있는 회복 동작에 잇는다
    // (navigationError.hpp · fileJobUi.cpp · documentWorkspaceWidget.cpp · HyperCompare compareWindow.cpp).
    enum class ErrorScreenIcon { Severity, MissingFolder, MissingFile, Locked, Reconnect, BrokenFile };
    struct ErrorScreen
    {
        QString title_, description_, hint_, impact_, summary_, details_;
        ErrorKind kind_ = ErrorKind::Unknown;
        ErrorScreenIcon icon_ = ErrorScreenIcon::Severity;
        bool network_ = false;
    };

    /// 목적격 조사 '을' · '를'. 한글은 받침으로, 숫자 · 로마자는 한국어로 읽는 소리로 고른다(받침: l 엘 · m 엠 · n 엔 ·
    /// r 알, 0 영 · 1 일 · 3 삼 · 6 육 · 7 칠 · 8 팔). 글자가 아니라 낱말로 읽는 확장자(zip 집 · mp3 엠피쓰리 등)는 표로.
    /// 소리 내어 읽지 않는 닫는 괄호와 따옴표는 먼저 뗀다.
    inline QString SpokenPart(const QString& Word)
    {
        auto Text = Word.trimmed();
        while (!Text.isEmpty() && QStringLiteral(")]}>:\"'’”\\/").contains(Text.back())) Text.chop(1);
        return Text;
    }
    inline std::optional<bool> FinalConsonant(const QString& Word)
    {
        const auto Text = SpokenPart(Word);
        if (Text.isEmpty()) return std::nullopt;
        const auto Last = Text.back().unicode();
        if (Last >= 0xAC00 && Last <= 0xD7A3) return (Last - 0xAC00) % 28 != 0;
        const auto Dot = Text.lastIndexOf('.');
        if (Dot >= 0 && Dot + 1 < Text.size()) {
            const auto Suffix = Text.mid(Dot + 1).toLower();
            for (const auto* Read : {"zip", "flac", "jpeg", "epub"}) if (Suffix == QLatin1StringView(Read)) return true;
            for (const auto* Read : {"mp3", "tar", "7z"}) if (Suffix == QLatin1StringView(Read)) return false;
        }
        const auto Letter = QChar(Last).toLower();
        if (Letter.isDigit()) return QStringLiteral("013678").contains(Letter);
        if (Letter.isLetter() && Last < 0x80) return QStringLiteral("lmnr").contains(Letter);
        return std::nullopt;
    }
    inline QString ObjectParticle(const QString& Word)
    {
        const auto Final = FinalConsonant(Word);
        return !Final ? QStringLiteral("을(를)") : *Final ? QStringLiteral("을") : QStringLiteral("를");
    }
    /// 주격 조사 '이' · '가'.
    inline QString SubjectParticle(const QString& Word)
    {
        const auto Final = FinalConsonant(Word);
        return !Final ? QStringLiteral("이(가)") : *Final ? QStringLiteral("이") : QStringLiteral("가");
    }
    /// 보조사 '은' · '는'.
    inline QString TopicParticle(const QString& Word)
    {
        const auto Final = FinalConsonant(Word);
        return !Final ? QStringLiteral("은(는)") : *Final ? QStringLiteral("은") : QStringLiteral("는");
    }
    /// 방향 · 수단의 조사 '으로' · '로'. ㄹ 받침(일 · 칠 · 팔 · 엘 · 알 포함)은 '로'다.
    inline QString DirectionParticle(const QString& Word)
    {
        const auto Final = FinalConsonant(Word);
        if (!Final) return QStringLiteral("(으)로");
        const auto Last = SpokenPart(Word).back();
        const auto Code = Last.unicode();
        const bool Rieul = Code >= 0xAC00 && Code <= 0xD7A3 ? (Code - 0xAC00) % 28 == 8 : QStringLiteral("178lLrR").contains(Last);
        return *Final && !Rieul ? QStringLiteral("으로") : QStringLiteral("로");
    }
    inline QString WithObject(const QString& Word) { return Word + ObjectParticle(Word); }
    inline QString WithTopic(const QString& Word) { return Word + TopicParticle(Word); }
    /// 영향 줄(er-01): 열지 못한 폴더의 상위 폴더가 실제로 있을 때 — 확인은 부르는 쪽(로컬 고정 드라이브만)이 한다.
    inline QString ParentOpenImpact(const QString& ParentName)
    { return QObject::tr("상위 폴더 %1 열 수 있습니다. 바뀐 파일은 없습니다.").arg(WithTopic(ParentName)); }
    inline QString WithSubject(const QString& Word) { return Word + SubjectParticle(Word); }

    namespace error_detail
    {
        /// 접힌 세부 정보 줄: 코드 · 공급자 · 대상 이름. 영어 · OS 원문은 넣지 않는다.
        inline QString CodeLine(const ErrorPresentation& P, const QString& Extra = {})
        {
            QStringList Parts;
            if (!P.code_.isEmpty()) Parts << P.code_;
            if (!Extra.isEmpty()) Parts << Extra;
            if (!P.provider_.isEmpty()) Parts << P.provider_;
            return Parts.join(QStringLiteral(" · "));
        }
        /// 펼친 세부 정보 · 복사 내용: 종류 · 코드 · Windows 오류 · 대상 · 공급자 + 시스템 메시지 원문.
        inline QString DetailText(const ErrorPresentation& P, const QStringList& Before = {})
        {
            QStringList Lines = Before;
            const auto Details = P.Details();
            if (!Details.isEmpty()) Lines << Details;
            // Native() 는 설명 자리에 OS 메시지(FormatMessage)를 둔다. 화면 문장은 우리 표가 맡으므로 원문은 여기에만.
            if (P.nativeCode_ && !P.description_.isEmpty()) Lines << QObject::tr("시스템 메시지: %1").arg(P.description_.simplified());
            return Lines.join('\n');
        }
        inline ErrorScreenIcon IconFor(ErrorKind Kind, bool Folder)
        {
            switch (Kind) {
            case ErrorKind::NotFound: return Folder ? ErrorScreenIcon::MissingFolder : ErrorScreenIcon::MissingFile;
            case ErrorKind::AccessDenied: return ErrorScreenIcon::Locked;
            default: return Folder ? ErrorScreenIcon::Severity : ErrorScreenIcon::BrokenFile;
            }
        }
        inline QString DriveOf(const QString& Path)
        {
            const auto Native = QString(Path).replace('/', '\\');
            const auto Plain = Native.startsWith(QLatin1String("\\\\?\\")) && !Native.startsWith(QLatin1String("\\\\?\\UNC\\")) ? Native.mid(4) : Native;
            return Plain.size() >= 2 && Plain[1] == ':' && Plain[0].isLetter() ? Plain.left(2).toUpper() : QString();
        }
        /// 드라이브 문자가 이 세션에 없는가(GetLogicalDrives). 매핑이 끊긴 네트워크 드라이브는 문자가 남으므로 없음이 아니다.
        inline bool DriveMissing(const QString& Drive)
        {
            if (Drive.size() != 2) return false;
            const auto Bit = Drive[0].toUpper().unicode() - 'A';
            return Bit >= 0 && Bit < 26 && !(GetLogicalDrives() & (1u << Bit));
        }
    }

    /// 파일 작업 실패(er-06) — Verb 는 "복사" · "이동" · "삭제" 처럼 명사형, Name 은 실패한 항목(여럿이면 개수 문장).
    /// Destination 은 대상 경로(작업 요청), Completed 는 끝낸 항목 수.
    inline ErrorScreen DescribeFileJobScreen(const ErrorPresentation& P, const QString& Verb, const QString& Name, int Failed,
        const QString& Destination, int Completed, bool Copying, bool SourceKept)
    {
        ErrorScreen S; S.kind_ = P.kind_;
        S.title_ = Failed > 1 || Name.isEmpty() ? QObject::tr("항목 %1개를 %2하지 못했습니다").arg(std::max(Failed, 1)).arg(Verb)
                                               : QObject::tr("%1 %2하지 못했습니다").arg(WithObject(Name), Verb);
        // 실패한 경로가 대상 경로 안이거나 그 위(드라이브 루트 등)면 대상 쪽 오류다.
        const auto Plain = [](QString Value) {
            Value.replace('/', '\\');
            if (Value.startsWith(QLatin1String("\\\\?\\UNC\\"))) Value = QStringLiteral("\\\\") + Value.mid(8);
            else if (Value.startsWith(QLatin1String("\\\\?\\"))) Value = Value.mid(4);
            while (Value.endsWith('\\')) Value.chop(1);
            return Value;
        };
        const auto Target = Plain(Destination), Where = Plain(P.path_);
        const bool OnTarget = !Target.isEmpty() && (Where.isEmpty() || Where.startsWith(Target, Qt::CaseInsensitive) || Target.startsWith(Where, Qt::CaseInsensitive));
        const auto Drive = error_detail::DriveOf(Where.isEmpty() ? Target : Where);
        switch (P.kind_) {
        case ErrorKind::NotFound:
            if (OnTarget && error_detail::DriveMissing(Drive)) {
                S.description_ = QObject::tr("대상 드라이브 %1 찾을 수 없습니다.").arg(WithObject(Drive));
                S.hint_ = QObject::tr("드라이브가 분리되었거나 경로를 잘못 입력했을 수 있습니다.");
            } else if (OnTarget) {
                S.description_ = QObject::tr("대상 폴더를 찾을 수 없습니다.");
                S.hint_ = QObject::tr("대상 경로가 이동 · 삭제되었거나 잘못 입력되었을 수 있습니다.");
            } else {
                S.description_ = QObject::tr("원본 항목을 찾을 수 없습니다.");
                S.hint_ = QObject::tr("작업을 시작한 뒤 이동되었거나 삭제되었을 수 있습니다.");
            }
            break;
        case ErrorKind::AccessDenied:
            S.description_ = OnTarget ? QObject::tr("대상 위치에 쓸 권한이 없습니다.") : QObject::tr("원본 항목에 접근할 권한이 없습니다.");
            S.hint_ = QObject::tr("파일과 폴더의 접근 권한을 확인하세요."); break;
        case ErrorKind::InUse:
            S.description_ = QObject::tr("다른 프로그램이 파일을 사용하고 있습니다.");
            S.hint_ = QObject::tr("사용 중인 파일을 닫은 뒤 다시 시도하세요."); break;
        case ErrorKind::DiskFull:
            S.description_ = QObject::tr("대상 드라이브의 저장 공간이 부족합니다.");
            S.hint_ = QObject::tr("여유 공간을 확보한 뒤 다시 시도하세요."); break;
        default:
            // 제품 코드는 이미 사람이 읽는 설명(표)을 갖고, OS 코드는 종류별 기본 문장을 쓴다(원문은 세부 정보).
            if (P.nativeCode_) { auto Plain = P; Plain.nativeCode_.reset(); error_detail::Defaults(Plain); S.description_ = Plain.description_; S.hint_ = Plain.recovery_; }
            else { S.description_ = P.description_; S.hint_ = P.recovery_; }
            break;
        }
        if (Copying) S.impact_ = Completed > 0 ? QObject::tr("원본은 그대로 있습니다. %1개는 %2했습니다.").arg(Completed).arg(Verb)
                                              : QObject::tr("원본은 그대로 있습니다. %1된 파일은 없습니다.").arg(Verb);
        else if (SourceKept) S.impact_ = QObject::tr("%1하지 못한 항목은 그대로 있습니다.").arg(Verb);
        S.summary_ = error_detail::CodeLine(P);
        S.details_ = error_detail::DetailText(P);
        S.icon_ = error_detail::IconFor(P.kind_, false);
        return S;
    }

    /// 편집기 · 뷰어 열기 실패(er-10..13). Path 는 연 파일, Error 는 세션의 구조화 오류(있으면 분류 · 경로 · 공급자).
    inline ErrorScreen DescribeDocumentScreen(const QString& Code, const QString& Path, const std::optional<storage::Error>& Error = std::nullopt)
    {
        auto P = Error ? DescribeError(*Error) : DescribeError(Code);
        if (P.code_.isEmpty()) P.code_ = Code;
        const QFileInfo Info(Path);
        const auto Name = Info.fileName().isEmpty() ? Path : Info.fileName();
        const auto Folder = QDir::toNativeSeparators(Info.absolutePath());
        const auto Suffix = Info.suffix().toLower();
        static const QStringList Audio{"mp3", "flac", "wav", "m4a", "aac", "ogg", "opus", "wma", "ape", "wv", "aiff", "aif", "mka", "mp4", "mkv", "webm", "avi", "mov"};
        ErrorScreen S;
        S.title_ = QObject::tr("%1 열지 못했습니다").arg(WithObject(Name));
        S.impact_ = QObject::tr("원본 파일은 바꾸지 않았습니다. 다른 탭은 그대로입니다.");
        const bool Missing = Code.contains("missing") || Code.contains("not-found") || P.kind_ == ErrorKind::NotFound;
        const bool Denied = Code.contains("denied") || P.kind_ == ErrorKind::AccessDenied;
        if (Missing) {
            S.kind_ = ErrorKind::NotFound; S.icon_ = ErrorScreenIcon::MissingFile;
            S.description_ = QObject::tr("%1에 이 파일이 없습니다.").arg(Folder);
            S.hint_ = QObject::tr("이동되었거나 삭제되었을 수 있습니다.");
            S.impact_ = QObject::tr("바뀐 파일은 없습니다. 다른 탭은 그대로입니다.");
        } else if (Denied) {
            S.kind_ = ErrorKind::AccessDenied; S.icon_ = ErrorScreenIcon::Locked;
            S.description_ = QObject::tr("이 파일을 읽을 권한이 없거나 다른 프로그램이 잠갔습니다.");
            S.hint_ = QObject::tr("파일의 접근 권한과 사용 중인 프로그램을 확인하세요.");
        } else if (Code == "document-too-many-lines") {
            S.kind_ = ErrorKind::LimitExceeded; S.icon_ = ErrorScreenIcon::BrokenFile;
            S.description_ = QObject::tr("줄이 너무 많아 열 수 없습니다. 텍스트는 약 21억 줄까지 열 수 있습니다.");
        } else if (Code == "document-memory") {
            S.icon_ = ErrorScreenIcon::BrokenFile;
            S.description_ = QObject::tr("메모리가 부족해 파일을 열지 못했습니다.");
            S.hint_ = QObject::tr("다른 문서나 프로그램을 닫은 뒤 다시 여세요.");
        } else if (Code == "document-text-too-large" || Code == "document-scratch-space") {
            // userAction_ is "needed/available" in bytes.
            const auto Sizes = Error ? QString::fromStdString(Error->userAction_).split('/') : QStringList{};
            const auto Size = [&](int Index) { return QLocale().formattedDataSize(Sizes.value(Index).toLongLong(), 1); };
            S.icon_ = ErrorScreenIcon::BrokenFile;
            if (Code == "document-text-too-large") {
                S.kind_ = ErrorKind::LimitExceeded;
                S.description_ = Sizes.size() == 2 ? QObject::tr("파일 크기는 %1이고, 텍스트는 %2까지 열 수 있습니다.").arg(Size(0), Size(1))
                                                   : QObject::tr("텍스트로 열 수 있는 크기를 넘었습니다.");
                S.hint_ = QObject::tr("파일을 나누거나 Ctrl+Q로 앞부분만 확인하세요.");
            } else {
                S.kind_ = ErrorKind::DiskFull;
                S.description_ = Sizes.size() == 2 ? QObject::tr("임시 폴더가 있는 드라이브에 %1가 필요하지만 %2만 남아 있습니다.").arg(Size(0), Size(1))
                                                   : QObject::tr("임시 폴더가 있는 드라이브의 공간이 부족합니다.");
                S.hint_ = QObject::tr("공간을 확보한 뒤 다시 여세요. 임시 파일은 문서를 닫으면 지워집니다.");
            }
        } else if (Code.contains("budget") || Code.contains("limit") || P.kind_ == ErrorKind::LimitExceeded) {
            S.kind_ = ErrorKind::LimitExceeded; S.icon_ = ErrorScreenIcon::BrokenFile;
            S.description_ = DescribeDocumentError(Code).description_;
        } else if (Code.contains("decode") || Code.contains("view-load") || Code.contains("format") || Code.contains("incomplete")
            || Code.contains("truncated") || P.kind_ == ErrorKind::Unknown || P.kind_ == ErrorKind::InvalidInput || P.kind_ == ErrorKind::Unsupported) {
            S.kind_ = ErrorKind::InvalidInput; S.icon_ = ErrorScreenIcon::BrokenFile;
            if (Audio.contains(Suffix)) {
                S.description_ = QObject::tr("미디어 데이터가 손상되었거나 중간에 끊겨 있어 재생할 수 없습니다.");
                S.hint_ = QObject::tr("녹음이나 복사가 끝나기 전에 저장된 파일일 수 있습니다.");
            } else if (Code.startsWith("document-decode")) {
                S.description_ = QObject::tr("파일 내용을 글자로 해석하지 못했습니다.");
                S.hint_ = QObject::tr("파일이 손상되었거나 다른 인코딩일 수 있습니다.");
            } else {
                S.description_ = Suffix.isEmpty() ? QObject::tr("파일 구조가 손상되어 내용을 읽을 수 없습니다.")
                                                  : QObject::tr("%1 구조가 손상되어 내용을 읽을 수 없습니다.").arg(Suffix.toUpper());
                S.hint_ = QObject::tr("내려받기나 복사가 중간에 끊긴 파일일 수 있습니다.");
            }
        } else {
            S.kind_ = P.kind_; S.icon_ = ErrorScreenIcon::BrokenFile;
            const auto Document = DescribeDocumentError(Code);
            S.description_ = Document.description_; S.hint_ = Document.recovery_;
        }
        S.summary_ = error_detail::CodeLine(P, Suffix);
        S.details_ = error_detail::DetailText(P, {QObject::tr("파일: %1").arg(QDir::toNativeSeparators(Path))});
        return S;
    }

    /// 비교 실패(er-20 · er-21). Side 는 1부터(FILE 1 · FILE 2 · BASE), 모르면 0.
    inline ErrorScreen DescribeCompareScreen(const QString& Code, int Side, const QString& Path)
    {
        auto P = DescribeError(Code);
        const QFileInfo Info(Path);
        const auto Name = Info.fileName().isEmpty() ? Path : Info.fileName();
        const auto SideName = Side > 0 ? QObject::tr("FILE %1").arg(Side) : QObject::tr("입력 파일");
        ErrorScreen S; S.kind_ = P.kind_;
        S.impact_ = QObject::tr("두 파일 모두 바꾸지 않았습니다.");
        const bool Missing = Code.contains("missing") || Code.contains("not-found") || P.kind_ == ErrorKind::NotFound;
        if (Missing) {
            S.kind_ = ErrorKind::NotFound; S.icon_ = ErrorScreenIcon::MissingFile;
            S.title_ = Name.isEmpty() ? QObject::tr("파일을 찾을 수 없어 비교하지 못했습니다") : QObject::tr("%1 찾을 수 없어 비교하지 못했습니다").arg(WithObject(Name));
            S.description_ = QObject::tr("%1 %2 없습니다.").arg(SideName, WithSubject(QDir::toNativeSeparators(Path)));
            S.hint_ = QObject::tr("이동되었거나 삭제되었을 수 있습니다.");
        } else if (Code.startsWith("document-decode")) {
            S.kind_ = ErrorKind::InvalidInput; S.icon_ = ErrorScreenIcon::BrokenFile;
            S.title_ = QObject::tr("%1 비교하지 못했습니다").arg(WithObject(Name.isEmpty() ? SideName : Name));
            const auto Encoding = Code.startsWith(QLatin1String("document-decode-invalid-")) ? Code.mid(24).toUpper() : QString();
            S.description_ = Encoding.isEmpty() ? QObject::tr("%1 본문을 글자로 해석하지 못했습니다.").arg(SideName)
                                                : QObject::tr("%1 본문을 글자로 해석하지 못했습니다(%2).").arg(SideName, Encoding);
            S.hint_ = QObject::tr("파일이 손상되었거나 텍스트가 아닐 수 있습니다. Hex로 비교하거나 인코딩을 골라 다시 비교하세요.");
        } else if (P.kind_ == ErrorKind::AccessDenied) {
            S.icon_ = ErrorScreenIcon::Locked;
            S.title_ = QObject::tr("%1 읽지 못해 비교하지 못했습니다").arg(WithObject(Name.isEmpty() ? SideName : Name));
            S.description_ = QObject::tr("%1 읽을 권한이 없거나 다른 프로그램이 잠갔습니다.").arg(WithObject(SideName));
            S.hint_ = QObject::tr("파일의 접근 권한과 사용 중인 프로그램을 확인하세요.");
        } else {
            S.icon_ = ErrorScreenIcon::BrokenFile;
            S.title_ = Name.isEmpty() ? QObject::tr("비교하지 못했습니다") : QObject::tr("%1 비교하지 못했습니다").arg(WithObject(Name));
            if (P.nativeCode_) { auto Plain = P; Plain.nativeCode_.reset(); error_detail::Defaults(Plain); S.description_ = Plain.description_; S.hint_ = Plain.recovery_; }
            else { S.description_ = P.description_; S.hint_ = P.recovery_; }
        }
        S.summary_ = error_detail::CodeLine(P);
        QStringList Before;
        if (!Path.isEmpty()) Before << QObject::tr("%1: %2").arg(SideName, QDir::toNativeSeparators(Path));
        S.details_ = error_detail::DetailText(P, Before);
        return S;
    }
}
