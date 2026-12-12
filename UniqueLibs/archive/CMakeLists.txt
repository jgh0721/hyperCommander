qt_add_library(hc_archive_creation STATIC
    creationPlan.cpp creationPlan.hpp
    creationJob.cpp creationJob.hpp
    creatorRegistry.cpp creatorRegistry.hpp
    creationSettings.cpp creationSettings.hpp
    creationDialog.cpp creationDialog.hpp
    stdafx.h
)
target_include_directories(hc_archive_creation PUBLIC ${PROJECT_SOURCE_DIR})
target_link_libraries(hc_archive_creation PUBLIC hc_builtin_sevenzip hc_builtin_iso hc_plugin_process hc_viewer_core Qt6::Widgets)
target_link_libraries(hc_archive_creation PRIVATE Qt6::Concurrent Fm::widgets)
target_compile_options(hc_archive_creation PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_precompile_headers(hc_archive_creation PRIVATE stdafx.h)

# Use the official extract-only GUI module. Keeping it in the Qt resource
# prevents deployment signing from rewriting the prefix of a user's archive.
set(SFX_TOOLS "${CMAKE_BINARY_DIR}/sevenzip-tools")
set(SFX_MODULE "${SFX_TOOLS}/official/7z.sfx")
set(SFX_SHA256 9598f3bbca8e95391b8a356aee2e4cab93d9ac26eea47159ec725a55cf3bb32f)
if(NOT EXISTS "${SFX_MODULE}")
    function(hc_fetch_sfx_tool name url digest)
        set(path "${SFX_TOOLS}/${name}")
        if(NOT EXISTS "${path}")
            file(DOWNLOAD "${url}" "${path}" EXPECTED_HASH "SHA256=${digest}" TLS_VERIFY ON)
        endif()
        file(SHA256 "${path}" actual)
        if(NOT actual STREQUAL digest)
            message(FATAL_ERROR "Unexpected 7-Zip tool: ${name}")
        endif()
    endfunction()
    hc_fetch_sfx_tool(7zr.exe "https://github.com/ip7z/7zip/releases/download/26.03/7zr.exe"
        ad4c82fadcbdf93c03b4fc440f300509c7d60c5c2f4d183e35d9d70d6957037d)
    hc_fetch_sfx_tool(7z2603-x64.exe "https://www.7-zip.org/a/7z2603-x64.exe"
        0859c524b8a63551848f0c246abddcb1d0b7b656b0fbfe879f8d85e61a9e6edd)
    execute_process(COMMAND "${SFX_TOOLS}/7zr.exe" x "${SFX_TOOLS}/7z2603-x64.exe"
        7z.sfx "-o${SFX_TOOLS}/official" -y COMMAND_ERROR_IS_FATAL ANY)
endif()
file(SHA256 "${SFX_MODULE}" SFX_ACTUAL)
if(NOT SFX_ACTUAL STREQUAL SFX_SHA256)
    message(FATAL_ERROR "7-Zip SFX module identity mismatch")
endif()
target_compile_definitions(hc_archive_creation PRIVATE HC_SFX_SHA256="${SFX_SHA256}")
qt_add_resources(hc_archive_creation hc_archive_sfx PREFIX "/hc/archive" BASE "${SFX_TOOLS}/official"
    FILES "${SFX_MODULE}")
