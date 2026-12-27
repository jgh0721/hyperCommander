if(NOT EXISTS "${HC_DEPLOY_EXE}" OR NOT EXISTS "${HC_QT_BIN}/windeployqt.exe")
    message(FATAL_ERROR "Qt deployment input missing: ${HC_DEPLOY_EXE} / ${HC_QT_BIN}")
endif()
get_filename_component(HC_OUTPUT "${HC_DEPLOY_EXE}" DIRECTORY)
# Multiple test/application targets share one configuration directory. Serialize
# deployment across MSBuild processes to avoid concurrently replacing Qt DLLs.
file(LOCK "${HC_OUTPUT}/.hc-qt-deploy.lock" GUARD PROCESS TIMEOUT 180)
include("${CMAKE_CURRENT_LIST_DIR}/DeployQtCache.cmake")
get_filename_component(HC_NAME "${HC_DEPLOY_EXE}" NAME_WE)
set(HC_RECEIPT "${HC_OUTPUT}/.hc-qt-deploy-cache/${HC_NAME}.txt")
hc_deploy_fingerprint(HC_CURRENT_FINGERPRINT)
if(NOT HC_FORCE_QT_DEPLOY AND EXISTS "${HC_RECEIPT}")
    file(READ "${HC_RECEIPT}" HC_PREVIOUS_FINGERPRINT)
    if(HC_CURRENT_FINGERPRINT STREQUAL HC_PREVIOUS_FINGERPRINT)
        message(STATUS "Qt runtime unchanged: ${HC_NAME} (${HC_CONFIG})")
        return()
    endif()
endif()

if(HC_CONFIG STREQUAL "Debug")
    set(HC_MODE --debug)
    set(HC_TEST_DLL Qt6Testd.dll)
else()
    set(HC_MODE --release)
    set(HC_TEST_DLL Qt6Test.dll)
endif()
set(ENV{PATH} "${HC_QT_BIN};$ENV{PATH}")
if(HC_VS_DIR AND EXISTS "${HC_VS_DIR}/VC")
    set(ENV{VCINSTALLDIR} "${HC_VS_DIR}/VC/")
endif()
# Custom kits may omit the translation catalog needed by windeployqt.
set(HC_TRANSLATION_ARGS)
# Plugins, translations and WebEngine data live under Libs/; Qt DLLs stay beside the exe.
# Each exe finds them through its embedded qt.conf (cmake/productQtConf/qt.conf).
set(HC_PLUGIN_ROOT "${HC_OUTPUT}/Libs")
# The Hybrid CRT kit's SQLite plugin imports the separately built SQLite DLL.
# Store it beside the plugin; the document search engine preloads this exact path.
if(HC_CONFIG STREQUAL "Debug")
    set(HC_SQLITE_DLL "sqlite3d.dll")
else()
    set(HC_SQLITE_DLL "sqlite3.dll")
endif()
if(EXISTS "${HC_QT_BIN}/${HC_SQLITE_DLL}")
    file(MAKE_DIRECTORY "${HC_PLUGIN_ROOT}/sqldrivers")
    file(COPY_FILE "${HC_QT_BIN}/${HC_SQLITE_DLL}" "${HC_PLUGIN_ROOT}/sqldrivers/${HC_SQLITE_DLL}" ONLY_IF_DIFFERENT)
else()
    message(FATAL_ERROR "The configured Qt kit is missing ${HC_SQLITE_DLL}")
endif()
if(HC_IMAGE_CODEC_PREFIX)
    file(GLOB HC_CODEC_DLLS "${HC_IMAGE_CODEC_PREFIX}/bin/*.dll")
    foreach(HC_CODEC_DLL IN LISTS HC_CODEC_DLLS)
        file(COPY "${HC_CODEC_DLL}" DESTINATION "${HC_PLUGIN_ROOT}/imageformats")
    endforeach()
    file(COPY "${HC_IMAGE_CODEC_PREFIX}/Licenses/" DESTINATION "${HC_OUTPUT}/Licenses/ImageCodecs")
    file(COPY "${CMAKE_CURRENT_LIST_DIR}/../tools/Build-ImageCodecs.ps1"
        DESTINATION "${HC_OUTPUT}/Licenses/ImageCodecs/build/tools")
    file(COPY "${CMAKE_CURRENT_LIST_DIR}/ImageCodecDav1d.cmake"
        DESTINATION "${HC_OUTPUT}/Licenses/ImageCodecs/build/cmake")
endif()
if(NOT EXISTS "${HC_QT_BIN}/../translations/catalogs.json")
    list(APPEND HC_TRANSLATION_ARGS --no-translations)
else()
    list(APPEND HC_TRANSLATION_ARGS --translationdir "${HC_PLUGIN_ROOT}/translations")
endif()
set(HC_PLUGIN_FILES)
if(HC_WITH_PLUGINS)
    include("${HC_PLUGIN_MANIFEST}")
    if(NOT HC_PLUGIN_FILES)
        message(FATAL_ERROR "No imported Qt plugins available for ${HC_DEPLOY_EXE}")
    endif()
endif()
set(HC_DEPLOY_ARGS ${HC_MODE}
        --qtpaths "${HC_QT_BIN}/qtpaths.exe"
        --dir "${HC_OUTPUT}" --libdir "${HC_OUTPUT}" --plugindir "${HC_PLUGIN_ROOT}"
        ${HC_TRANSLATION_ARGS} --compiler-runtime --no-plugins "${HC_DEPLOY_EXE}" ${HC_PLUGIN_FILES}
)
execute_process(
    COMMAND "${HC_QT_BIN}/windeployqt.exe" ${HC_DEPLOY_ARGS}
    RESULT_VARIABLE HC_RESULT OUTPUT_VARIABLE HC_STDOUT ERROR_VARIABLE HC_STDERR
    TIMEOUT 120
)
get_filename_component(HC_NAME "${HC_DEPLOY_EXE}" NAME_WE)
file(WRITE "${HC_OUTPUT}/${HC_NAME}-windeployqt.log" "${HC_STDOUT}\n${HC_STDERR}")
if(NOT HC_RESULT STREQUAL "0" AND HC_STDERR MATCHES "Unable to find the platform plugin" AND HC_WITH_PLUGINS)
    # windeployqt checks its PE-based platform search even with --no-plugins.
    # Bypass only that module check; still scan all selected plugins for their
    # dependency closure, then copy Gui and plugins from imported Qt targets.
    execute_process(
        COMMAND "${HC_QT_BIN}/windeployqt.exe" --no-gui ${HC_DEPLOY_ARGS}
        RESULT_VARIABLE HC_RESULT OUTPUT_VARIABLE HC_STDOUT ERROR_VARIABLE HC_STDERR
        TIMEOUT 120
    )
    file(APPEND "${HC_OUTPUT}/${HC_NAME}-windeployqt.log" "\nImported-plugin fallback:\n${HC_STDOUT}\n${HC_STDERR}")
    if(HC_RESULT STREQUAL "0")
        file(COPY "${HC_GUI_DLL}" DESTINATION "${HC_OUTPUT}")
    endif()
endif()
if(NOT HC_RESULT STREQUAL "0")
    message(FATAL_ERROR "windeployqt failed for ${HC_NAME}: ${HC_STDOUT}\n${HC_STDERR}")
endif()
# windeployqt also places SQL dependencies beside the executable. The product
# loads SQLite from Libs/sqldrivers and the MySQL plugin needs its client there.
file(REMOVE "${HC_OUTPUT}/${HC_SQLITE_DLL}")
if(EXISTS "${HC_OUTPUT}/libmariadb.dll")
    file(COPY_FILE "${HC_QT_BIN}/libmariadb.dll" "${HC_PLUGIN_ROOT}/sqldrivers/libmariadb.dll" ONLY_IF_DIFFERENT)
    file(REMOVE "${HC_OUTPUT}/libmariadb.dll")
endif()
foreach(HC_PLUGIN IN LISTS HC_PLUGIN_FILES)
    get_filename_component(HC_PLUGIN_PARENT "${HC_PLUGIN}" DIRECTORY)
    get_filename_component(HC_PLUGIN_TYPE "${HC_PLUGIN_PARENT}" NAME)
    file(COPY "${HC_PLUGIN}" DESTINATION "${HC_PLUGIN_ROOT}/${HC_PLUGIN_TYPE}")
endforeach()
if(HC_WITH_TEST)
    file(COPY_FILE "${HC_QT_BIN}/${HC_TEST_DLL}" "${HC_OUTPUT}/${HC_TEST_DLL}" ONLY_IF_DIFFERENT)
endif()
if(HC_RUNTIME_FILE)
    file(COPY "${HC_RUNTIME_FILE}" DESTINATION "${HC_OUTPUT}")
endif()
# The FFmpeg backend's DLLs live in Libs/ffmpeg, never beside the exe: every updater since
# v2026.10.18.3 owns Libs/, so they cannot raise minimumFromVersion. The app preloads them.
if(HC_WITH_PLUGINS AND EXISTS "${HC_PLUGIN_ROOT}/multimedia")
    include("${CMAKE_CURRENT_LIST_DIR}/ProductLayout.cmake")
    file(GLOB HC_FFMPEG_DLLS "${HC_QT_BIN}/avfilter-*.dll" "${HC_QT_BIN}/avcodec-*.dll" "${HC_QT_BIN}/avformat-*.dll" "${HC_QT_BIN}/avutil-*.dll"
        "${HC_QT_BIN}/swresample-*.dll" "${HC_QT_BIN}/swscale-*.dll")
    file(MAKE_DIRECTORY "${HC_OUTPUT}/${HC_LAYOUT_FfmpegLibraries}")
    # Retire superseded ABI versions in an incremental build directory.
    file(GLOB HC_STAGED_FFMPEG "${HC_OUTPUT}/${HC_LAYOUT_FfmpegLibraries}/*.dll")
    foreach(HC_STAGED_DLL IN LISTS HC_STAGED_FFMPEG)
        get_filename_component(HC_STAGED_NAME "${HC_STAGED_DLL}" NAME)
        if(HC_STAGED_NAME MATCHES "^(avfilter|avcodec|avformat|avutil|swresample|swscale)-[0-9]+[.]dll$"
            AND NOT EXISTS "${HC_QT_BIN}/${HC_STAGED_NAME}")
            file(REMOVE "${HC_STAGED_DLL}")
        endif()
    endforeach()
    foreach(HC_FFMPEG_DLL IN LISTS HC_FFMPEG_DLLS)
        get_filename_component(HC_FFMPEG_NAME "${HC_FFMPEG_DLL}" NAME)
        file(COPY_FILE "${HC_FFMPEG_DLL}" "${HC_OUTPUT}/${HC_LAYOUT_FfmpegLibraries}/${HC_FFMPEG_NAME}" ONLY_IF_DIFFERENT)
        file(REMOVE "${HC_OUTPUT}/${HC_FFMPEG_NAME}")
    endforeach()
    # LGPL 2.1 notice: the kit's attribution page carries the license text; the README records this build.
    set(HC_FFMPEG_LICENSES "${HC_OUTPUT}/Licenses/FFmpeg")
    file(MAKE_DIRECTORY "${HC_FFMPEG_LICENSES}")
    get_filename_component(HC_QT_ROOT "${HC_QT_BIN}" DIRECTORY)
    file(READ "${HC_QT_ROOT}/src/ffmpeg/qt-ffmpeg-build.json" HC_FFMPEG_BUILD)
    string(JSON HC_FFMPEG_VERSION GET "${HC_FFMPEG_BUILD}" Version)
    # Include the unmodified notices for every port linked by this specific FFmpeg kit.
    string(JSON HC_PORT_COUNT LENGTH "${HC_FFMPEG_BUILD}" LinkedPorts)
    math(EXPR HC_LAST_PORT "${HC_PORT_COUNT} - 1")
    foreach(HC_PORT_INDEX RANGE ${HC_LAST_PORT})
        string(JSON HC_PORT GET "${HC_FFMPEG_BUILD}" LinkedPorts ${HC_PORT_INDEX})
        file(SIZE "${HC_QT_ROOT}/src/ffmpeg/licenses/${HC_PORT}.txt" HC_NOTICE_SIZE)
        if(NOT HC_NOTICE_SIZE)
            message(FATAL_ERROR "Missing FFmpeg notice: ${HC_PORT}")
        endif()
    endforeach()
    file(COPY "${HC_QT_ROOT}/src/ffmpeg/" DESTINATION "${HC_FFMPEG_LICENSES}")
    foreach(HC_COMPONENT IN ITEMS libjpeg-turbo zlib-ng wuffs openssl)
        file(COPY "${HC_QT_ROOT}/src/${HC_COMPONENT}/LICENSE.txt" DESTINATION "${HC_OUTPUT}/Licenses/${HC_COMPONENT}")
    endforeach()
    file(READ "${HC_QT_ROOT}/qt-build-info.json" HC_QT_INFO)
    string(JSON HC_QT_SDK GET "${HC_QT_INFO}" Tools VcpkgInstalled)
    file(MAKE_DIRECTORY "${HC_OUTPUT}/Licenses/ImageCodecs" "${HC_OUTPUT}/Licenses/libmariadb")
    file(COPY_FILE "${HC_QT_SDK}/share/libmariadb/copyright" "${HC_OUTPUT}/Licenses/libmariadb/LICENSE.txt" ONLY_IF_DIFFERENT)
    file(COPY_FILE "${HC_QT_SDK}/share/libpng/copyright" "${HC_OUTPUT}/Licenses/ImageCodecs/libpng.txt" ONLY_IF_DIFFERENT)
    if(EXISTS "${HC_QT_ROOT}/doc/qtmultimedia/qtmultimedia-attribution-ffmpeg.html")
        file(COPY_FILE "${HC_QT_ROOT}/doc/qtmultimedia/qtmultimedia-attribution-ffmpeg.html" "${HC_FFMPEG_LICENSES}/LICENSE.html" ONLY_IF_DIFFERENT)
    endif()
    list(TRANSFORM HC_FFMPEG_DLLS REPLACE "^.*/" "")
    list(JOIN HC_FFMPEG_DLLS ", " HC_FFMPEG_NAMES)
    file(WRITE "${HC_FFMPEG_LICENSES}/README.txt"
        "FFmpeg libraries used for video playback, audio preview and media conversion.\n"
        "Files: ${HC_LAYOUT_FfmpegLibraries}/{${HC_FFMPEG_NAMES}}\n"
        "Build: FFmpeg ${HC_FFMPEG_VERSION} shared libraries of the Qt 6.12 kit, LGPL 2.1 or later (configured without --enable-gpl and --enable-nonfree).\n"
        "License: GNU Lesser General Public License version 2.1 or later. The full text is in LICENSE.html.\n"
        "Video filters use libass, FreeType, HarfBuzz, FriBidi, Brotli, bzip2, libpng, zlib and oneVPL.\n"
        "See licenses/ for original component notices.\n"
        "Build configuration and complete linked port list: qt-ffmpeg-build.json.\n"
        "Source: https://ffmpeg.org/releases/ffmpeg-${HC_FFMPEG_VERSION}.tar.xz\n"
        "The libraries are dynamically linked and may be replaced by a compatible build of the same major version.\n")
endif()
# windeployqt always writes WebEngine data under --dir; the embedded qt.conf reads Data=Libs.
if(IS_DIRECTORY "${HC_OUTPUT}/resources")
    file(COPY "${HC_OUTPUT}/resources" DESTINATION "${HC_PLUGIN_ROOT}")
    file(REMOVE_RECURSE "${HC_OUTPUT}/resources")
endif()
# Qt always searches applicationDirPath() too: drop the old flat layout so it cannot shadow Libs/.
foreach(HC_OLD IN ITEMS platforms imageformats iconengines styles generic networkinformation tls sqldrivers printsupport multimedia translations qml)
    file(REMOVE_RECURSE "${HC_OUTPUT}/${HC_OLD}")
endforeach()
file(REMOVE "${HC_OUTPUT}/qt.conf")
message(STATUS "Qt runtime deployed: ${HC_NAME} (${HC_CONFIG})")

hc_deploy_fingerprint(HC_CURRENT_FINGERPRINT)
file(WRITE "${HC_RECEIPT}" "${HC_CURRENT_FINGERPRINT}")
