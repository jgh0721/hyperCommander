include_guard(GLOBAL)
# cmake/remote/Bootstrap.ps1 verifies and builds both configurations.
set(HC_REMOTE_DEPS "${PROJECT_SOURCE_DIR}/_build/remote-deps" CACHE PATH "Remote dependency workspace")
block()
    set(Root "${HC_REMOTE_DEPS}/out/libssh")
    if(NOT EXISTS "${Root}/Release/bin/ssh.dll" OR NOT EXISTS "${Root}/Debug/bin/ssh.dll" OR NOT EXISTS "${HC_REMOTE_DEPS}/notices/libssh/COPYING")
        message(FATAL_ERROR "Prepare libssh with pwsh -File cmake/remote/Bootstrap.ps1 -Destination \"${HC_REMOTE_DEPS}\"")
    endif()
    file(SHA256 "${HC_REMOTE_DEPS}/cache/libssh-0.12.2.tar.xz" SourceHash)
    file(SHA256 "${HC_REMOTE_DEPS}/agent.diff" PatchHash)
    if(NOT SourceHash STREQUAL "49560f677d96e3706a904ac2de1116e25f3680937d51e5c92198fcba4a1c1e9f"
            OR NOT PatchHash STREQUAL "71a3fb8029320c64783de115e8e6500958fb2027129e543cb6e53717765c3f35")
        message(FATAL_ERROR "Unexpected libssh source or Windows agent patch")
    endif()
    add_library(hc_remote_ssh SHARED IMPORTED GLOBAL)
    foreach(Config IN ITEMS Debug Release)
        if(NOT EXISTS "${Root}/${Config}/bin/ssh.dll" OR NOT EXISTS "${Root}/${Config}/lib/ssh.lib")
            message(FATAL_ERROR "Run Build-Ssh.ps1 -Config ${Config} under ${HC_REMOTE_DEPS}")
        endif()
        string(TOUPPER "${Config}" Upper)
        set_property(TARGET hc_remote_ssh APPEND PROPERTY IMPORTED_CONFIGURATIONS ${Upper})
        set_target_properties(hc_remote_ssh PROPERTIES
            IMPORTED_IMPLIB_${Upper} "${Root}/${Config}/lib/ssh.lib"
            IMPORTED_LOCATION_${Upper} "${Root}/${Config}/bin/ssh.dll")
    endforeach()
    set_target_properties(hc_remote_ssh PROPERTIES
        MAP_IMPORTED_CONFIG_RELWITHDEBINFO Release MAP_IMPORTED_CONFIG_MINSIZEREL Release
        INTERFACE_INCLUDE_DIRECTORIES "${Root}/Release/include")
endblock()
