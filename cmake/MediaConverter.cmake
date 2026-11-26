# Compile against the public headers for the Qt kit's FFmpeg ABI. The runtime
# libraries are already deployed under Libs/ffmpeg by DeployQt.cmake.
include(FetchContent)
FetchContent_Declare(hc_ffmpeg_headers
    URL https://ffmpeg.org/releases/ffmpeg-8.1.2.tar.xz
    URL_HASH SHA256=464beb5e7bf0c311e68b45ae2f04e9cc2af88851abb4082231742a74d97b524c
    SOURCE_SUBDIR hc-public-headers-only)
FetchContent_MakeAvailable(hc_ffmpeg_headers)
set(HC_AV_IMPORT_DIR "${CMAKE_CURRENT_BINARY_DIR}/ffmpeg-import")
file(MAKE_DIRECTORY "${HC_AV_IMPORT_DIR}/libavutil")
# Public configure values for the supported x86-64 Windows kit.
file(WRITE "${HC_AV_IMPORT_DIR}/libavutil/avconfig.h"
    "#pragma once\n#define AV_HAVE_BIGENDIAN 0\n#define AV_HAVE_FAST_UNALIGNED 1\n")
add_library(hc_media_ffmpeg INTERFACE)
# Exposing the source root would shadow the C++ standard <version> header.
foreach(HC_AV_MODULE IN ITEMS libavutil libavcodec libavformat libswscale libswresample)
    file(COPY "${hc_ffmpeg_headers_SOURCE_DIR}/${HC_AV_MODULE}" DESTINATION "${HC_AV_IMPORT_DIR}" FILES_MATCHING PATTERN "*.h")
endforeach()
target_include_directories(hc_media_ffmpeg SYSTEM INTERFACE "${HC_AV_IMPORT_DIR}")
get_target_property(HC_MEDIA_QT_CORE Qt6::Core IMPORTED_LOCATION_RELEASE)
get_filename_component(HC_MEDIA_QT_BIN "${HC_MEDIA_QT_CORE}" DIRECTORY)
foreach(HC_AV_DLL IN ITEMS avutil-60 swresample-6 swscale-9 avcodec-62 avformat-62)
    set(HC_AV_PATH "${HC_MEDIA_QT_BIN}/${HC_AV_DLL}.dll")
    if(NOT EXISTS "${HC_AV_PATH}")
        message(FATAL_ERROR "Matching FFmpeg library missing from the Qt kit: ${HC_AV_PATH}")
    endif()
    # The Qt kit ships DLLs without MSVC import libraries. Generate import
    # stubs from the actual exports. No second copy of FFmpeg is linked.
    execute_process(COMMAND "${CMAKE_LINKER}" /dump /exports "${HC_AV_PATH}"
        OUTPUT_VARIABLE HC_AV_EXPORTS COMMAND_ERROR_IS_FATAL ANY)
    string(REGEX MATCHALL "\n[ \t]*[0-9]+[ \t]+[0-9A-Fa-f]+[ \t]+[0-9A-Fa-f]+[ \t]+[A-Za-z_][A-Za-z_0-9]*" HC_AV_ROWS "${HC_AV_EXPORTS}")
    if(NOT HC_AV_ROWS)
        message(FATAL_ERROR "Cannot read FFmpeg exports from ${HC_AV_PATH}")
    endif()
    set(HC_AV_DEF "LIBRARY ${HC_AV_DLL}.dll\nEXPORTS\n")
    foreach(HC_AV_ROW IN LISTS HC_AV_ROWS)
        string(REGEX MATCH "[A-Za-z_][A-Za-z_0-9]*$" HC_AV_SYMBOL "${HC_AV_ROW}")
        string(APPEND HC_AV_DEF "${HC_AV_SYMBOL}\n")
    endforeach()
    file(WRITE "${HC_AV_IMPORT_DIR}/${HC_AV_DLL}.def" "${HC_AV_DEF}")
    execute_process(COMMAND "${CMAKE_AR}" /nologo /machine:x64 "/def:${HC_AV_IMPORT_DIR}/${HC_AV_DLL}.def"
        "/out:${HC_AV_IMPORT_DIR}/${HC_AV_DLL}.lib" COMMAND_ERROR_IS_FATAL ANY OUTPUT_QUIET)
    target_link_libraries(hc_media_ffmpeg INTERFACE "${HC_AV_IMPORT_DIR}/${HC_AV_DLL}.lib")
    target_link_options(hc_media_ffmpeg INTERFACE "/DELAYLOAD:${HC_AV_DLL}.dll")
endforeach()
target_link_libraries(hc_media_ffmpeg INTERFACE delayimp)
qt_add_library(hc_media_converter STATIC
    ${PROJECT_SOURCE_DIR}/UniqueLibs/media/mediaConversion.cpp
    ${PROJECT_SOURCE_DIR}/UniqueLibs/media/cueSheet.cpp
    ${PROJECT_SOURCE_DIR}/UniqueLibs/media/trackCodec.cpp
    ${PROJECT_SOURCE_DIR}/UniqueLibs/media/conversionEngine.cpp)
target_include_directories(hc_media_converter PRIVATE "${PROJECT_SOURCE_DIR}")
target_precompile_headers(hc_media_converter PRIVATE "${PROJECT_SOURCE_DIR}/UniqueLibs/media/stdafx.h")
target_compile_options(hc_media_converter PRIVATE /utf-8)
target_link_libraries(hc_media_converter PUBLIC Qt6::Core Qt6::Gui PRIVATE hc_media_ffmpeg)
if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    qt_add_executable(hc_media_tests "${PROJECT_SOURCE_DIR}/tests/tstMediaConverter.cpp" "${PROJECT_SOURCE_DIR}/UniqueLibs/media/mediaDialog.cpp")
    target_link_libraries(hc_media_tests PRIVATE hc_media_converter Qt6::Test Qt6::Widgets Qt6::Concurrent Fm::widgets Fm::style)
    target_include_directories(hc_media_tests PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/UniqueLibs/media" "${PROJECT_SOURCE_DIR}/commonLibs")
    target_compile_options(hc_media_tests PRIVATE /utf-8)
    add_test(NAME hc.media COMMAND hc_media_tests)
    hc_enable_qt_deployment(hc_media_tests TEST PLUGINS)
endif()
