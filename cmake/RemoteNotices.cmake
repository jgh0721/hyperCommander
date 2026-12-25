set(HC_REMOTE_NOTICES
    Licenses/libssh/NOTICE.txt
    Licenses/libssh/COPYING
    Licenses/libssh/AUTHORS
    Licenses/libssh/OpenSSL-LICENSE.txt
    Licenses/libssh/agent.diff
    Licenses/libssh/Build-Ssh.ps1
    Licenses/libssh/Hybrid.cmake
    Licenses/libssh/source-lock.json
    Licenses/libssh/libssh-0.12.2.tar.xz
    Licenses/TagZlib/copyright
    Licenses/ghostty-vt/NOTICE.txt
    Licenses/ghostty-vt/libghostty-vt-third-party.json
    Licenses/ghostty-vt/LICENSE
    Licenses/ghostty-vt/Zig-LICENSE
    Licenses/ghostty-vt/aro/LICENSE
    Licenses/ghostty-vt/aro/LICENSE-UNICODE
    Licenses/ghostty-vt/highway/LICENSE
    Licenses/ghostty-vt/highway/LICENSE-BSD3
    Licenses/ghostty-vt/simdutf/LICENSE-APACHE
    Licenses/ghostty-vt/simdutf/LICENSE-MIT
    Licenses/ghostty-vt/translate_c/LICENSE
    Licenses/ghostty-vt/uucode/LICENSE-UNICODE
    Licenses/ghostty-vt/uucode/LICENSE.md
    Licenses/ghostty-vt/wuffs/LICENSE
    Licenses/ghostty-vt/wuffs/LICENSE-APACHE
    Licenses/ghostty-vt/wuffs/LICENSE-MIT
    Licenses/ghostty-vt/uucode/licenses/LICENSE_Bjoern_Hoehrmann
    Licenses/ghostty-vt/uucode/licenses/LICENSE_unicode)
foreach(Required IN LISTS HC_REMOTE_NOTICES)
    if(NOT EXISTS "${SOURCE}/${Required}" OR IS_DIRECTORY "${SOURCE}/${Required}")
        message(FATAL_ERROR "Required remote notice is absent: ${Required}")
    endif()
    file(SIZE "${SOURCE}/${Required}" Size)
    if(NOT Size)
        message(FATAL_ERROR "Required remote notice is empty: ${Required}")
    endif()
endforeach()
