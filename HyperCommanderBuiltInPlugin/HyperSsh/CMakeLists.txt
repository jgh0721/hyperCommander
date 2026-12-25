include("${PROJECT_SOURCE_DIR}/cmake/RemoteLibssh.cmake")
add_library(HyperSsh SHARED engine.cpp api.h peerClient.cpp server/server.cpp server/peer.h)
set_target_properties(HyperSsh PROPERTIES AUTOMOC OFF AUTOUIC OFF HC_NATIVE_EXECUTABLE TRUE
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>/Addons/WFX/HyperSsh")
target_include_directories(HyperSsh PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(HyperSsh PRIVATE /utf-8)
target_link_options(HyperSsh PRIVATE "LINKER:/DEFAULTLIB:ucrt$<$<CONFIG:Debug>:d>.lib"
    "LINKER:/NODEFAULTLIB:libucrt$<$<CONFIG:Debug>:d>.lib")
target_link_libraries(HyperSsh PRIVATE hc_remote_ssh ws2_32)
set(Pins "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/sshPins.hpp")
add_custom_command(OUTPUT "${Pins}"
    COMMAND "${CMAKE_COMMAND}" "-DPINS=${Pins}" "-DENGINE=$<TARGET_FILE:HyperSsh>"
        "-DSSH=$<TARGET_FILE:hc_remote_ssh>" "-DROOT=${CMAKE_BINARY_DIR}/$<CONFIG>"
        "-DDEPS=${HC_REMOTE_DEPS}" "-DVT=$<TARGET_FILE:hc_terminal_vt>" ${HC_PACKAGE_SIGN_ARGS}
        -P "${CMAKE_CURRENT_SOURCE_DIR}/package.cmake"
    DEPENDS HyperSsh HyperSsh.json source-lock.json package.cmake hc_remote_ssh hc_terminal_vt "${PROJECT_SOURCE_DIR}/cmake/remote/NOTICE.txt" "${PROJECT_SOURCE_DIR}/cmake/remote/Terminal.txt"
        "${PROJECT_SOURCE_DIR}/cmake/remote/Build-Ssh.ps1" "${PROJECT_SOURCE_DIR}/cmake/remote/Hybrid.cmake" VERBATIM)
add_custom_target(hc_hyperssh_package DEPENDS "${Pins}")
qt_add_library(hc_remote_loader STATIC ../../pluginHost/remote/loader/loader.cpp)
target_include_directories(hc_remote_loader PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>" "${PROJECT_SOURCE_DIR}/commonLibs/remote")
target_link_libraries(hc_remote_loader PUBLIC hc_remote_wire PRIVATE bcrypt)
target_compile_options(hc_remote_loader PRIVATE /utf-8)
target_compile_definitions(hc_remote_loader PRIVATE NOMINMAX HC_REMOTE_SIGNED=$<AND:$<BOOL:${HC_PRODUCT_SIGNING}>,$<CONFIG:Release>>)
add_dependencies(hc_remote_loader hc_hyperssh_package)
