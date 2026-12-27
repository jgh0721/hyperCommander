/// 모듈


/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <cstdio>
#include <cstring>

// 임시 폴더에서 DLL이나 설치된 Git 없이 --version 검증까지 통과할 작은 실행 파일.
int main( int Count, char** Args )
{
    if( Count == 2 && std::strcmp( Args[1], "--hold" ) == 0 )
    {
        std::puts( "ready" );
        std::fflush( stdout );
        std::getchar();
        return 0;
    }
    if( Count != 2 || std::strcmp( Args[1], "--version" ) ) return 1;
    std::puts( std::strstr( Args[0], "git-lfs" ) ? "git-lfs/3.8.1 (fixture)" : "git version 2.56.1.windows.2" );
    return 0;
}
