#pragma once
#include "UniqueLibs/errorPresentation.hpp"

#include "commonLibs/storage/storage.hpp"
#include <QDir>
#include <QFileInfo>
#include <QObject>
#include <QString>
#include <qt_windows.h>
#include <iterator>

namespace hc::ui
{
    struct NavigationErrorText
    {
        QString summary_;
        QString recovery_;
        QString details_;
        bool network_ = false;      // 네트워크 연결 실패(원격 경로 또는 네트워크 Win32 오류)
        bool redirected_ = false;   // 원격 데스크톱 리디렉션(\\tsclient)
    };

    inline NavigationErrorText DescribeNavigationError(const storage::Error& Error, const QString& Path)
    {
        using storage::ErrorCategory;
        NavigationErrorText Text;
        auto NativePath = QDir::toNativeSeparators(Path);
        const auto Code = QString::fromStdString(Error.code_);
        const bool NetworkFailure = Code == "win32:53" || Code == "win32:59" || Code == "win32:64"
            || Code == "win32:67" || Code == "win32:1201" || Code == "win32:1219" || Code == "win32:1222"
            || Code == "win32:1231" || Code == "win32:1232" || Code == "win32:1326";
        const bool Remote = NativePath.startsWith("\\\\") || NetworkFailure;
        Text.network_ = NetworkFailure;
        const bool Redirected = NativePath.compare("\\\\tsclient", Qt::CaseInsensitive) == 0
            || NativePath.startsWith("\\\\tsclient\\", Qt::CaseInsensitive);
        Text.redirected_ = Redirected;
        if (Code == "file-container-not-supported") {
            Text.summary_ = QObject::tr("선택한 파일을 열 수 있는 컨테이너 플러그인이 없습니다.");
            Text.recovery_ = QObject::tr("파일 형식과 플러그인의 활성화·적용 조건을 확인하세요.");
        } else if (Error.category_ == ErrorCategory::Cancelled) {
            Text.summary_ = QObject::tr("폴더 목록 조회를 취소했습니다.");
            Text.recovery_ = QObject::tr("다시 시도를 누르면 같은 폴더를 다시 조회합니다.");
        } else if (Error.category_ == ErrorCategory::AccessDenied) {
            Text.summary_ = QObject::tr("이 폴더에 접근할 권한이 없습니다.");
            Text.recovery_ = Remote ? QObject::tr("연결 계정의 공유 폴더 접근 권한을 확인한 뒤 다시 시도하세요.")
                : QObject::tr("폴더 접근 권한을 확인하세요. 관리자 권한으로도 시스템 보호 폴더에 접근하지 못할 수 있습니다.");
        } else if (Redirected) {
            Text.summary_ = QObject::tr("원격 데스크톱에서 공유한 드라이브나 폴더를 열지 못했습니다.");
            Text.recovery_ = QObject::tr("원격 데스크톱 연결이 유지되고 있는지 확인하세요. 연결 옵션의 ‘로컬 리소스 → 자세히 → 드라이브’에서 공유할 드라이브를 선택한 뒤 다시 연결하세요.");
        } else if (Error.category_ == ErrorCategory::NotFound) {
            Text.summary_ = QObject::tr("폴더를 찾을 수 없습니다.");
            Text.recovery_ = QObject::tr("폴더가 이동하거나 삭제되었는지 확인하고, 경로를 다시 입력하세요.");
        } else if (Error.category_ == ErrorCategory::BudgetExceeded) {
            Text.summary_ = QObject::tr("폴더 목록이 조회 한도를 초과했습니다.");
            Text.recovery_ = QObject::tr("필요한 하위 폴더의 경로를 직접 입력해 여세요.");
        } else if (Error.category_ == ErrorCategory::Unsupported) {
            Text.summary_ = QObject::tr("이 위치에서는 폴더 목록 조회를 지원하지 않습니다.");
            Text.recovery_ = QObject::tr("이전 위치로 돌아가거나 다른 폴더 경로를 입력하세요.");
        } else if (Remote) {
            Text.summary_ = QObject::tr("네트워크 폴더에 연결하지 못했습니다.");
            Text.recovery_ = QObject::tr("서버와 네트워크 연결 상태, 공유 이름을 확인한 뒤 다시 시도하세요.");
        } else {
            Text.summary_ = QObject::tr("폴더 목록을 읽지 못했습니다.");
            Text.recovery_ = QObject::tr("드라이브 연결 상태와 폴더 경로를 확인한 뒤 다시 시도하세요.");
        }
        Text.details_ = QObject::tr("경로: %1").arg(NativePath);
        if (!Error.nativePath_.empty() && QString::fromStdString(Error.nativePath_) != Path)
            Text.details_ += QObject::tr("\n실패한 항목: %1").arg(QDir::toNativeSeparators(QString::fromStdString(Error.nativePath_)));
        const auto Presented = DescribeError(Error);
        Text.details_ += '\n' + Presented.Text();
        return Text;
    }

    /// 패널 이동 오류의 오류 화면(er-01 없음 · er-02 권한 · er-03 네트워크 · er-04 깨진 압축). File 은 실패한 대상이
    /// 폴더가 아니라 파일(압축 · 컨테이너로 연 파일)인가 — 그때는 이 폴더에 머무르므로 문장을 '열 수 없음'으로 쓴다.
    inline ErrorScreen DescribeNavigationScreen(const storage::Error& Error, const QString& Path, bool File)
    {
        using storage::ErrorCategory;
        const auto Text = DescribeNavigationError(Error, Path);
        const auto Presented = DescribeError(Error);
        const auto Native = QDir::toNativeSeparators(Path);
        const auto Code = QString::fromStdString(Error.code_);
        const QFileInfo Info(QDir::fromNativeSeparators(Path));
        auto Name = Info.fileName();
        if (Name.isEmpty()) Name = Native;
        auto Parent = QDir::toNativeSeparators(Info.path());
        if (Parent == Native || Parent == QStringLiteral(".")) Parent.clear();
        const bool Remote = Native.startsWith(QLatin1String("\\\\")) || Text.network_;
        // \\서버\공유 — 네트워크 오류의 제목은 공유 이름으로.
        QString Share = Native;
        if (Native.startsWith(QLatin1String("\\\\"))) {
            const auto Parts = Native.mid(2).split('\\', Qt::SkipEmptyParts);
            if (Parts.size() >= 2) Share = QStringLiteral("\\\\%1\\%2").arg(Parts[0], Parts[1]);
            else if (Parts.size() == 1) Share = QStringLiteral("\\\\") + Parts[0];
        }
        ErrorScreen S; S.kind_ = Presented.kind_;
        S.impact_ = File ? QObject::tr("파일은 바꾸지 않았고 이 폴더에 머뭅니다.") : QObject::tr("바뀐 파일은 없습니다.");
        if (Code == "file-container-not-supported") {
            S.title_ = QObject::tr("%1 열 수 없습니다").arg(WithObject(Name));
            S.description_ = QObject::tr("이 파일을 폴더처럼 열 수 있는 컨테이너 플러그인이 없습니다.");
            S.hint_ = Text.recovery_; S.icon_ = ErrorScreenIcon::BrokenFile;
        } else if (Error.category_ == ErrorCategory::Cancelled) {
            S.kind_ = ErrorKind::Cancelled;
            S.title_ = QObject::tr("%1 목록 조회를 취소했습니다").arg(Name);
            S.description_ = Text.summary_; S.hint_ = Text.recovery_;
        } else if (Error.category_ == ErrorCategory::AccessDenied) {
            S.kind_ = ErrorKind::AccessDenied; S.icon_ = ErrorScreenIcon::Locked;
            S.title_ = QObject::tr("%1에 접근할 권한이 없습니다").arg(Name);
            S.description_ = Remote ? QObject::tr("연결한 계정에 이 공유 폴더를 열 권한이 없습니다.")
                                    : File ? QObject::tr("이 파일을 열 권한이 없습니다.") : QObject::tr("이 폴더를 열 권한이 없습니다.");
            S.hint_ = Text.recovery_;
            S.impact_ = QObject::tr("바뀐 것은 없습니다.");
        } else if (Text.redirected_) {
            S.title_ = QObject::tr("원격 데스크톱에서 공유한 드라이브를 열지 못했습니다");
            S.description_ = Text.summary_; S.hint_ = Text.recovery_; S.network_ = true; S.icon_ = ErrorScreenIcon::Reconnect;
        } else if (Error.category_ == ErrorCategory::NotFound) {
            S.kind_ = ErrorKind::NotFound; S.icon_ = File ? ErrorScreenIcon::MissingFile : ErrorScreenIcon::MissingFolder;
            S.title_ = QObject::tr("%1 찾을 수 없습니다").arg(WithObject(Name));
            S.description_ = Parent.isEmpty() ? QObject::tr("이 경로에 폴더가 없습니다.")
                                              : File ? QObject::tr("%1 안에 이 이름의 파일이 없습니다.").arg(Parent) : QObject::tr("%1 안에 이 이름의 폴더가 없습니다.").arg(Parent);
            S.hint_ = QObject::tr("이동 · 삭제되었거나 이름이 바뀌었을 수 있습니다.");
        } else if (Error.category_ == ErrorCategory::BudgetExceeded) {
            S.kind_ = ErrorKind::LimitExceeded;
            S.title_ = QObject::tr("%1 목록이 조회 한도를 넘었습니다").arg(Name);
            S.description_ = Text.summary_; S.hint_ = Text.recovery_;
        } else if (File) {
            // 압축 · 컨테이너로 연 파일: 목록 형식을 읽지 못함(손상 · 지원하지 않는 형식).
            S.icon_ = ErrorScreenIcon::BrokenFile;
            S.title_ = QObject::tr("%1 열 수 없습니다").arg(WithObject(Name));
            S.description_ = QObject::tr("파일 구조가 손상되었거나 지원하지 않는 형식이어서 안의 목록을 읽지 못했습니다.");
            S.hint_ = QObject::tr("내려받기가 덜 끝났거나 확장자와 실제 형식이 다를 수 있습니다.");
        } else if (Error.category_ == ErrorCategory::Unsupported) {
            S.title_ = QObject::tr("%1 열 수 없습니다").arg(WithObject(Name));
            S.description_ = Text.summary_; S.hint_ = Text.recovery_;
        } else if (Remote) {
            S.network_ = true; S.icon_ = ErrorScreenIcon::Reconnect;
            S.title_ = QObject::tr("%1에 연결하지 못했습니다").arg(Share);
            S.description_ = QObject::tr("서버가 응답하지 않거나 네트워크 연결이 끊겼습니다.");
            S.hint_ = Text.recovery_;
            S.impact_ = QObject::tr("바뀐 것은 없습니다.");
        } else {
            S.title_ = QObject::tr("%1 열 수 없습니다").arg(WithObject(Name));
            S.description_ = Text.summary_; S.hint_ = Text.recovery_;
        }
        S.summary_ = error_detail::CodeLine(Presented);
        S.details_ = Text.details_;
        if (Presented.nativeCode_ && !Presented.description_.isEmpty() && !S.details_.contains(Presented.description_.simplified()))
            S.details_ += '\n' + QObject::tr("시스템 메시지: %1").arg(Presented.description_.simplified());
        return S;
    }
}
