#include "stdafx.h"
#include "gitErrorText.hpp"

/// 모듈
#include "UniqueLibs/git/core/gitProgram.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git::ui
{
ErrorText Describe( const storage::Error& Failure )
{
    const auto& Code = Failure.code_;
    const auto tr = []( const char* Text ) { return QCoreApplication::translate( "GitError", Text ); };
    const auto Path = QDir::toNativeSeparators( QString::fromStdString( Failure.nativePath_ ) );
    if( Code == code::ProgramMissing )
        return { tr( "이 PC에는 Git이 없습니다" ), tr( "HyperCommander 전용으로 내려받으면 바로 쓸 수 있습니다.\n전용 폴더에 풀기만 하므로 다른 프로그램과 PC 설정은 바뀌지 않습니다." ) };
    if( Code == code::ProgramOld )
    {
        const auto Known = KnownProgram();
        const auto Version = Known && !Known->skippedVersion_.isNull() ? Known->skippedVersion_.toString() + " · " : QString{};
        return { tr( "설치된 Git이 오래되었습니다" ), Version + tr( "커밋 폴더를 열려면 %1 이상이 필요합니다.\n설치된 Git은 그대로 두고 HyperCommander만 새 버전을 쓸 수 있습니다." ).arg( MinimumVersion().toString() ) };
    }
    if( Code == code::Untrusted )
        return { tr( "이 저장소를 신뢰할까요?" ), tr( "저장소 설정에는 Git을 실행할 때 함께 실행되는 프로그램을 적을 수 있습니다. 아는 사람이 만든 저장소만 신뢰하세요.\n\n신뢰하지 않아도 파일은 볼 수 있습니다. Git 표시와 커밋 폴더만 쓰지 못합니다." ) };
    if( Code == code::NotRepository )
        return { tr( "Git 저장소가 아닙니다" ), tr( "저장소 안의 폴더에서 다시 시도하세요." ) };
    if( Code == code::RepositoryMissing )
        return { tr( "커밋 폴더를 다시 열지 못했습니다" ), Path.isEmpty() ? tr( "저장소가 옮겨졌거나 지워졌습니다. 옮긴 위치를 확인하세요." )
            : tr( "%1에 저장소가 없습니다. 옮긴 위치를 알려 주면 탭과 즐겨찾기의 주소를 함께 바꿉니다." ).arg( Path ) };
    if( Code == code::CommitMissing )
        return { tr( "커밋을 찾지 못했습니다" ), tr( "브랜치나 태그 이름, 커밋 번호를 확인하세요." ) };
    if( Code == code::PathMissing )
        return { tr( "이 커밋에는 해당 경로가 없습니다" ), tr( "다른 커밋을 고르거나 커밋의 맨 위 폴더에서 찾아보세요." ) };
    if( Code == code::ObjectMissing )
        return { tr( "이 버전의 내용이 아직 없습니다" ), tr( "부분 복제한 저장소입니다. 원격에서 파일 내용을 받아야 합니다." ) };
    if( Code == code::LfsPointer )
        return { tr( "커밋에는 실제 파일의 주소만 있습니다" ), tr( "Git LFS로 저장한 파일입니다. 실제 내용을 보려면 LFS에서 파일을 받아야 합니다." ) };
    if( Code == code::LfsMissing )
        return { tr( "이 저장소에는 Git LFS가 필요합니다" ), tr( "Git LFS를 설치한 뒤 다시 시도하세요." ) };
    if( Code == code::Submodule )
        return { tr( "다른 저장소를 가리키는 항목입니다" ), tr( "서브모듈의 내용은 해당 저장소에서 확인하세요." ) };
    if( Code == code::Locked )
        return { tr( "다른 Git 작업이 저장소를 잠그고 있습니다" ), tr( "그 작업이 끝나면 다시 시도하세요. HyperCommander는 잠금 파일을 스스로 지우지 않습니다." ) };
    if( Code == code::TimedOut )
        return { tr( "Git이 응답하지 않습니다" ), tr( "저장소와 드라이브 연결을 확인한 뒤 다시 시도하세요." ) };
    if( Failure.category_ == storage::ErrorCategory::Cancelled )
        return { tr( "Git 작업을 중지했습니다" ), tr( "필요할 때 다시 시도하세요." ) };
    return { tr( "Git 작업을 마치지 못했습니다" ), Code == code::Failed && !Failure.userAction_.empty()
        ? QString::fromStdString( Failure.userAction_ ) : tr( "저장소와 Git 프로그램을 확인한 뒤 다시 시도하세요." ) };
}
}
