cmake_minimum_required(VERSION 4.2)
set(HC_PRODUCT_VERSION "2026.12.24.1")
project(HyperCommander VERSION ${HC_PRODUCT_VERSION} LANGUAGES CXX RC)

include(cmake/build.version.cmake)
hc_split_version("${HC_PRODUCT_VERSION}" HC_VER_MAJOR HC_VER_MINOR HC_VER_PATCH HC_VER_TWEAK)
configure_file("${PROJECT_SOURCE_DIR}/UniqueLibs/solTypeDefs_Ver.hpp.in"
    "${PROJECT_SOURCE_DIR}/UniqueLibs/solTypeDefs_Ver.hpp" @ONLY NEWLINE_STYLE CRLF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTORCC ON)
if(MSVC)
    # Keep matching Release linker symbols separately from the portable runtime.
    add_link_options("$<$<CONFIG:Release>:/DEBUG>" "$<$<CONFIG:Release>:/OPT:REF>" "$<$<CONFIG:Release>:/OPT:ICF>")
endif()
# qt_add_executable applies the selected kit's Hybrid CRT policy.

option(BUILD_TESTING "Build product validation targets" OFF)
option(HC_BUILD_CONTENT_BENCH "Build the content index measurement tool" OFF)
option(HC_ENABLE_LOCAL_TEST_TOOLS "Register tests using local PowerShell tools" OFF)
include(CTest)
if(NOT BUILD_TESTING)
    # Retire the root test traversal left by an older validation configure.
    file(WRITE "${CMAKE_BINARY_DIR}/CTestTestfile.cmake" "# Product configuration: testing is disabled.\n")
endif()

option(HC_LOCAL_INSTALL "Signed local installation with HyperInspector, never for publication" OFF)
if(HC_LOCAL_INSTALL)
    # Share approved runtime inputs only. Never share binaries or build flags.
    set(HC_PRODUCT_CACHE "${PROJECT_SOURCE_DIR}/_build/vc2026-qt612")
    if(EXISTS "${HC_PRODUCT_CACHE}/CMakeCache.txt")
        set(HC_LOCAL_INPUTS HC_ENABLE_RHWP HC_RHWP_BUNDLE_DIRECTORY HC_RHWP_APPROVED_MANIFEST_SHA256
            HC_RHWP_PRODUCT_RUNTIME_DIRECTORY HC_RHWP_APPROVED_INVENTORY_SHA256
            HC_EPUB_PRODUCT_RUNTIME_DIRECTORY HC_EPUB_APPROVED_INVENTORY_SHA256
            HC_EPUB_PYTHON_EXECUTABLE HC_IMAGE_CODEC_ROOT)
        load_cache("${HC_PRODUCT_CACHE}" READ_WITH_PREFIX HC_INPUT_ ${HC_LOCAL_INPUTS})
        foreach(key IN LISTS HC_LOCAL_INPUTS)
            if(DEFINED HC_INPUT_${key})
                set(${key} "${HC_INPUT_${key}}")
            endif()
        endforeach()
    endif()
endif()
option(HC_BUILD_INSPECTOR "Build HyperInspector" OFF)
option(HC_ENABLE_INSPECTOR_PROBE "Enable local developer UI inspection" OFF)
option(HC_BUILD_HYPERCOMPARE_ONLY "Configure only the standalone compare utility" OFF)
if(HC_BUILD_HYPERCOMPARE_ONLY)
    find_package(Qt6 6.12.1 REQUIRED COMPONENTS Core Gui Widgets Svg Concurrent Network)
    qt_standard_project_setup(REQUIRES 6.12)
    add_subdirectory(UniqueLibs/fonts)
    set(FMSTYLE_WITH_QTITAN OFF CACHE BOOL "" FORCE)
    foreach(Option IN ITEMS DEMO LABS GALLERY DESIGNER_PLUGIN EXAMPLES TESTS)
        set(FMSTYLE_BUILD_${Option} OFF CACHE BOOL "" FORCE)
    endforeach()
    add_subdirectory(externalLibs/waterColorStyle watercolor EXCLUDE_FROM_ALL)
    include(cmake/TextEditorEngines.cmake)
    include(cmake/QtDeployment.cmake)
    add_subdirectory(HyperCompare)
    if(HC_BUILD_INSPECTOR OR HC_ENABLE_INSPECTOR_PROBE)
        add_subdirectory(HyperInspector)
    endif()
    hc_finalize_qt_deployment()
    return()
endif()

find_package(Qt6 6.12.1 REQUIRED COMPONENTS
    Core
    CorePrivate
    Concurrent
    Gui
    GuiPrivate
    Sql
    Svg
    Xml
    Network
    UiTools
    PrintSupport
    Widgets
    WidgetsPrivate
    # 오디오 미리 듣기. QtDeployment.cmake가 이 디렉터리의 IMPORTED_TARGETS에서 FFmpeg 플러그인을 찾는다.
    Multimedia
)
qt_standard_project_setup(REQUIRES 6.12)
add_subdirectory(UniqueLibs/fonts)

include_directories( ${CMAKE_CURRENT_LIST_DIR} )
include_directories( ${CMAKE_CURRENT_LIST_DIR}/UniqueLibs )
# Product builds consume only the libraries; standalone waterColor tests stay isolated.
set(FMSTYLE_WITH_QTITAN ON CACHE BOOL "" FORCE)
foreach(Option IN ITEMS DEMO LABS GALLERY DESIGNER_PLUGIN EXAMPLES TESTS)
    set(FMSTYLE_BUILD_${Option} OFF CACHE BOOL "" FORCE)
endforeach()
if(QTITAN_SOURCE_DIR)
    message(FATAL_ERROR "Product builds require generated Qtitan sources; clear QTITAN_SOURCE_DIR.")
endif()
add_subdirectory(externalLibs/waterColorStyle watercolor EXCLUDE_FROM_ALL)
# This kit builds JPEG and FFmpeg against its Hybrid CRT vcpkg triplet.
get_filename_component(HC_QT_ROOT "${Qt6_DIR}/../../.." ABSOLUTE)
file(READ "${HC_QT_ROOT}/qt-build-info.json" HC_QT_BUILD_INFO)
string(JSON HC_QT_SDK GET "${HC_QT_BUILD_INFO}" Tools VcpkgInstalled)
file(TO_CMAKE_PATH "${HC_QT_SDK}" HC_QT_SDK)
include(cmake/TagDependencies.cmake)
include(cmake/ImageCodecs.cmake)
include(cmake/QtDeployment.cmake)
include(cmake/ProductLayout.cmake)
include(cmake/ProductSigning.cmake)
option(HC_PRODUCT_SIGNING "Require code signatures on distributed Release products" ON)
set(HC_SIGNING_CACHE "${PROJECT_SOURCE_DIR}/_build/signing-cache" CACHE PATH "Verified canonical code signing cache")
set(HC_SIGNING_SCRIPT "${PROJECT_SOURCE_DIR}/tools/update/Sign-ProductFile.ps1" CACHE FILEPATH "Product signer for isolated worktree builds")
set(HC_PACKAGE_SIGN_ARGS "-DCONFIG=$<CONFIG>")
if(HC_LOCAL_INSTALL)
    if(NOT HC_BUILD_INSPECTOR OR NOT HC_ENABLE_INSPECTOR_PROBE OR NOT HC_PRODUCT_SIGNING
            OR CMAKE_BINARY_DIR STREQUAL "${HC_PRODUCT_CACHE}")
        message(FATAL_ERROR "Use the dedicated vc2026-local preset for local installation")
    endif()
elseif(HC_ENABLE_INSPECTOR_PROBE AND HC_PRODUCT_SIGNING)
    message(FATAL_ERROR "Developer probes cannot be signed for distribution")
endif()
if(HC_PRODUCT_SIGNING)
    list(APPEND HC_PACKAGE_SIGN_ARGS
        "-DHC_SIGNING_SCRIPT=${HC_SIGNING_SCRIPT}"
        "-DHC_SIGNING_CACHE=${HC_SIGNING_CACHE}")
endif()
include(cmake/TagHeif.cmake)
include(cmake/TagChromaprint.cmake)
include(cmake/TagXmp.cmake)
include(cmake/TagExifTool.cmake)
set(HC_SELECTED_SCRIPT_RUNTIME "sol2")
add_subdirectory(commonLibs/remote)
add_subdirectory(UniqueLibs/workspace)
qt_add_library(hc_remote_ui STATIC UniqueLibs/remote/ui/questions.cpp
    UniqueLibs/remote/ui/connections.cpp UniqueLibs/remote/ui/connections.hpp)
target_compile_options(hc_remote_ui PRIVATE /utf-8)
target_compile_definitions(hc_remote_ui PRIVATE NOMINMAX)
target_link_libraries(hc_remote_ui PUBLIC hc_remote_wire Fm::widgets Fm::style Qt6::Widgets bcrypt)
# The product and the tests each bring their own client.
qt_add_library(hc_remote_shell STATIC UniqueLibs/remote/shellSession.cpp UniqueLibs/remote/shellSession.hpp)
target_compile_options(hc_remote_shell PRIVATE /utf-8)
target_compile_definitions(hc_remote_shell PRIVATE NOMINMAX)
target_include_directories(hc_remote_shell PRIVATE "${PROJECT_SOURCE_DIR}/commonLibs/remote")
target_link_libraries(hc_remote_shell PUBLIC hc_remote_wire)
add_subdirectory(commonLibs/scripting)
add_subdirectory(commonLibs/terminal)
add_subdirectory(UniqueLibs/terminal)
add_subdirectory(UniqueLibs/remote/conpty)
add_subdirectory(UniqueLibs/remote/peer)
add_subdirectory(UniqueLibs/remote/peer/compare)
add_subdirectory(UniqueLibs/passwords)
add_subdirectory(UniqueLibs/git)
add_subdirectory(UniqueLibs/books)

qt_add_library(hc_viewer_core STATIC
    commonLibs/viewer/viewer.cpp
    commonLibs/viewer/viewer.hpp
    commonLibs/operations/jobScheduler.cpp
    commonLibs/operations/jobScheduler.hpp
    commonLibs/operations/providerInteractionTask.hpp
    commonLibs/operations/writeRecovery.hpp
    commonLibs/operations/selectionPlan.hpp
)
# The core uses the kit's CRT settings but has no Qt headers or linkage.
set_target_properties(hc_viewer_core PROPERTIES AUTOMOC OFF AUTOUIC OFF)
target_include_directories(hc_viewer_core PUBLIC ${PROJECT_SOURCE_DIR})
target_compile_options(hc_viewer_core PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
qt_add_library(hc_viewer_qt STATIC
    UniqueLibs/batchRenameJournal.cpp
    UniqueLibs/batchRenameJournal.hpp
    UniqueLibs/renameMask.cpp
    UniqueLibs/renameMask.hpp
    UniqueLibs/qtJobJournal.cpp
    UniqueLibs/qtJobJournal.hpp
    UniqueLibs/qtDurableOutcomes.cpp
    UniqueLibs/qtPagedStorage.cpp
    UniqueLibs/qtPagedStorage.hpp
    UniqueLibs/qtItemOutcomeStore.cpp
    UniqueLibs/qtItemOutcomeStore.hpp
    UniqueLibs/qtViewerProvider.cpp
    UniqueLibs/qtViewerProvider.hpp
    UniqueLibs/qtViewerSurface.cpp
    UniqueLibs/qtViewerSurface.hpp
    UniqueLibs/qtViewerChoices.cpp
    UniqueLibs/qtViewerChoices.hpp
    UniqueLibs/qtViewerHost.cpp
    UniqueLibs/qtViewerHost.hpp
)
target_link_libraries(hc_viewer_qt PUBLIC hc_viewer_core hc_plugin_viewer_qt Qt6::Widgets PRIVATE Fm::widgets)
target_compile_options(hc_viewer_qt PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)

add_subdirectory(HyperCommanderBuiltInPlugin/HyperSsh)
add_subdirectory(pluginHost)
include(cmake/TextEditorEngines.cmake)
# SQLite 문서(설계 261113 8.4 · 9절). 제품은 Qt 키트의 sqlite3.dll(SEE 포함, SQLITE_DLL=1) 하나를 C API 로 쓴다.
# 그 DLL 은 exe 옆이 아니라 Libs\sqldrivers 에 있으므로 지연 로드로 링크하고, hc::sqlite::Runtime::Load() 가 그 경로로
# 먼저 불러 둔다(문서 검색의 QSQLITE 도 같은 함수). SEE 활성화 문구는 로컬 전용 UniqueLibs/sqlite_see_activate.hpp
# (.gitignore)에만 있고, 없으면 SEE 없이 빌드된다.
qt_add_library(hc_sqlite_runtime STATIC
    "${PROJECT_SOURCE_DIR}/UniqueLibs/document/sqlite/sqliteConnection.cpp"
    "${PROJECT_SOURCE_DIR}/UniqueLibs/document/sqlite/sqliteConnection.hpp"
    "${PROJECT_SOURCE_DIR}/UniqueLibs/document/sqlite/sqliteRuntime.cpp"
    "${PROJECT_SOURCE_DIR}/UniqueLibs/document/sqlite/sqliteRuntime.hpp"
    "${PROJECT_SOURCE_DIR}/UniqueLibs/document/sqlite/sqliteApi.hpp")
# QtCore 만 쓰므로(문서 검색 코어 · hc-search-index 도 링크한다) 검색 코어의 가벼운 stdafx.h 를 쓴다.
target_include_directories(hc_sqlite_runtime PUBLIC ${PROJECT_SOURCE_DIR} PRIVATE
    ${PROJECT_SOURCE_DIR}/UniqueLibs/document/search/core)
target_link_libraries(hc_sqlite_runtime PUBLIC Qt6::Core "$<TARGET_LINKER_FILE_DIR:Qt6::Core>/sqlite3$<$<CONFIG:Debug>:d>.lib" delayimp)
# hc-search-index 처럼 SQLite C API 를 부르지 않는 대상은 지연 로드할 것이 없다(LNK4199).
target_link_options(hc_sqlite_runtime INTERFACE "/DELAYLOAD:sqlite3$<$<CONFIG:Debug>:d>.dll" "/IGNORE:4199")
target_precompile_headers(hc_sqlite_runtime PRIVATE "${PROJECT_SOURCE_DIR}/UniqueLibs/document/search/core/stdafx.h")
target_compile_options(hc_sqlite_runtime PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)

add_subdirectory(HyperEditor)
add_subdirectory(HyperCommanderBuiltInPlugin/HyperTag)
qt_add_library(hc_document_open STATIC
    UniqueLibs/document/documentOpenController.cpp UniqueLibs/document/documentOpenController.hpp
    UniqueLibs/document/documentHandlerMenu.cpp UniqueLibs/document/documentHandlerMenu.hpp
    UniqueLibs/document/documentHandlerCatalog.cpp UniqueLibs/document/documentHandlerSettings.hpp
    UniqueLibs/viewerVerification.cpp UniqueLibs/viewerVerification.hpp
    UniqueLibs/nativeMaterializer.cpp)
target_include_directories(hc_document_open PRIVATE
    ${PROJECT_SOURCE_DIR}/HyperCommander ${PROJECT_SOURCE_DIR}/commonLibs
    ${PROJECT_SOURCE_DIR}/commonLibs/fmt-10.2.0/include)
target_link_libraries(hc_document_open PUBLIC hc_document_core hc_viewer_qt PRIVATE hc_document_broker hc_package_verification Fm::style hc_passwords Qt6::Concurrent advapi32 shell32 ole32)
target_compile_options(hc_document_open PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_subdirectory(HyperCommanderBuiltInPlugin)
add_subdirectory(UniqueLibs/archive)
add_subdirectory(HyperCommanderUpdater)
target_link_libraries(HyperEditor PRIVATE hc_update_core)
# HyperCommanderBuiltInPlugin/HyperViewer validates this pinned package during configure.
# HWP F3 uses the product SDI entry outside the UI-restricted plugin Job.
target_compile_definitions(hc_document_broker PRIVATE
    HC_PACKAGE_RHWP_INVENTORY_SHA256="${HC_RHWP_APPROVED_INVENTORY_SHA256}")
if(HC_RHWP_PRODUCT_RUNTIME_DIRECTORY AND HC_RHWP_APPROVED_INVENTORY_SHA256)
    target_compile_definitions(hc_document_open PRIVATE HC_RHWP_F3_RUNTIME=1)
    file(READ "${HC_RHWP_PRODUCT_RUNTIME_DIRECTORY}/runtime-inventory.json" HC_RHWP_PRODUCT_INVENTORY)
    string(JSON HC_RHWP_PRODUCT_PROFILE GET "${HC_RHWP_PRODUCT_INVENTORY}" profile)
    if(HC_RHWP_PRODUCT_PROFILE STREQUAL "native-editor")
        target_compile_definitions(hc_document_open PRIVATE HC_RHWP_F4_RUNTIME=1)
    endif()
endif()
add_subdirectory(HyperSearchIndexer)
add_subdirectory(HyperIndexer)
add_subdirectory(commonLibs/system/registry)
add_subdirectory(UniqueLibs/registry)
qt_add_library(hc_environment_process STATIC UniqueLibs/system/environmentProcessProtocol.cpp UniqueLibs/system/environmentProcessProtocol.hpp)
target_include_directories(hc_environment_process PUBLIC "${PROJECT_SOURCE_DIR}" PRIVATE "${PROJECT_SOURCE_DIR}/commonLibs/system/registry" "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin" "${PROJECT_SOURCE_DIR}/commonLibs")
target_precompile_headers(hc_environment_process PRIVATE "${PROJECT_SOURCE_DIR}/commonLibs/system/registry/stdafx.h")
target_compile_definitions(hc_environment_process PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(hc_environment_process PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_environment_process PUBLIC hc_system Qt6::Core)
qt_add_library(hc_environment STATIC UniqueLibs/system/environmentStorage.cpp UniqueLibs/system/environmentStorage.hpp
    UniqueLibs/system/environmentSnapshot.cpp UniqueLibs/system/environmentSnapshot.hpp
    UniqueLibs/system/environmentProfiles.cpp UniqueLibs/system/environmentProfiles.hpp
    UniqueLibs/system/environmentModel.cpp UniqueLibs/system/environmentModel.hpp
    UniqueLibs/system/environmentTransfer.cpp UniqueLibs/system/environmentTransfer.hpp
    UniqueLibs/system/environmentSession.cpp UniqueLibs/system/environmentSession.hpp
    UniqueLibs/system/environmentApplication.cpp UniqueLibs/system/environmentApplication.hpp
    UniqueLibs/system/environmentRuntime.cpp UniqueLibs/system/environmentRuntime.hpp
    UniqueLibs/system/environmentPathProbe.cpp UniqueLibs/system/environmentPathProbe.hpp)
target_include_directories(hc_environment PUBLIC "${PROJECT_SOURCE_DIR}" PRIVATE "${PROJECT_SOURCE_DIR}/commonLibs/system/registry" "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin" "${PROJECT_SOURCE_DIR}/commonLibs")
target_precompile_headers(hc_environment PRIVATE "${PROJECT_SOURCE_DIR}/commonLibs/system/registry/stdafx.h")
target_compile_definitions(hc_environment PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(hc_environment PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_environment PUBLIC hc_registry_models hc_registry_transactions hc_system hc_environment_process Qt6::Concurrent PRIVATE shell32 ole32 advapi32)
qt_add_library(hc_environment_editors STATIC HyperCommander/UIs/environmentEditors.cpp HyperCommander/UIs/environmentEditors.hpp
    HyperCommander/UIs/environmentDialogs.cpp HyperCommander/UIs/environmentDialogs.hpp
    HyperCommander/UIs/environmentCommandFinder.cpp HyperCommander/UIs/environmentCommandFinder.hpp
    HyperCommander/UIs/environmentProfileEditor.cpp HyperCommander/UIs/environmentProfileEditor.hpp)
target_include_directories(hc_environment_editors PUBLIC "${PROJECT_SOURCE_DIR}" PRIVATE "${PROJECT_SOURCE_DIR}/commonLibs/system/registry" "${PROJECT_SOURCE_DIR}/commonLibs" "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin")
target_precompile_headers(hc_environment_editors PRIVATE "${PROJECT_SOURCE_DIR}/commonLibs/system/registry/stdafx.h")
target_compile_definitions(hc_environment_editors PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(hc_environment_editors PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_environment_editors PUBLIC hc_environment hc_registry_editors PRIVATE Qtitan::Grid)

# Process/service collection and control. Qt-free; Windows 10 APIs are allowed here
# because UniqueLibs/HyperCommander still build with the Windows 7 SDK target.
qt_add_library(hc_system STATIC
    commonLibs/system/ntApi.cpp
    commonLibs/system/ntApi.hpp
    commonLibs/system/processSnapshot.cpp
    commonLibs/system/processSnapshot.hpp
    commonLibs/system/processInfo.cpp
    commonLibs/system/processInfo.hpp
    commonLibs/system/processActions.cpp
    commonLibs/system/processActions.hpp
    commonLibs/system/imageInfo.cpp
    commonLibs/system/imageInfo.hpp
    commonLibs/system/serviceControl.cpp
    commonLibs/system/serviceControl.hpp
    commonLibs/system/defenderExclusion.cpp
    commonLibs/system/defenderExclusion.hpp
)
target_sources(hc_system PUBLIC
    commonLibs/system/environmentTypes.hpp
    commonLibs/system/environmentBackend.hpp
    commonLibs/system/environmentMerge.hpp
    commonLibs/system/environmentAnalysis.hpp
    commonLibs/system/processEnvironment.hpp
)
set_target_properties(hc_system PROPERTIES AUTOMOC OFF AUTOUIC OFF)
target_include_directories(hc_system PUBLIC ${PROJECT_SOURCE_DIR})
target_compile_definitions(hc_system PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
    _WIN32_WINNT=0x0A00 WINVER=0x0A00 NTDDI_VERSION=0x0A000006)
target_link_libraries(hc_system PUBLIC advapi32 wintrust crypt32 version user32 shell32 ole32 oleaut32 wbemuuid)
target_compile_options(hc_system PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
qt_add_library(hc_file_locks STATIC
    UniqueLibs/nativeFileLocks.cpp
    UniqueLibs/nativeFileLocks.hpp
    UniqueLibs/fileLockService.cpp
    UniqueLibs/fileLockService.hpp
    UniqueLibs/adminChannel.cpp
    UniqueLibs/adminChannel.hpp
    UniqueLibs/systemSessionService.cpp
    UniqueLibs/systemSessionService.hpp
)
target_include_directories(hc_file_locks PRIVATE
    ${PROJECT_SOURCE_DIR}/HyperCommanderAdmin
    ${PROJECT_SOURCE_DIR}/commonLibs
)
target_link_libraries(hc_file_locks PUBLIC Qt6::Core hc_system hc_registry_transactions hc_environment_process PRIVATE hc_index_storage Qt6::Network advapi32 shell32 rstrtmgr)
target_compile_definitions(hc_file_locks PRIVATE NOMINMAX UNICODE _UNICODE)
target_compile_options(hc_file_locks PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_subdirectory(HyperCommanderAdmin)
target_link_libraries(HyperCommanderAdmin PRIVATE hc_file_locks)
target_link_libraries(HyperCommanderAdmin PRIVATE hc_update_core)
qt_add_library(hc_tag_engines STATIC UniqueLibs/meta/tagEngines.cpp UniqueLibs/meta/exifToolBridge.cpp)
target_include_directories(hc_tag_engines PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin"
    "${PROJECT_SOURCE_DIR}/commonLibs" "${CMAKE_BINARY_DIR}/HyperCommanderBuiltInPlugin/HyperTag/$<CONFIG>")
target_link_libraries(hc_tag_engines PUBLIC Qt6::Core PRIVATE hc_update_core advapi32)
target_compile_options(hc_tag_engines PRIVATE /utf-8)
target_compile_definitions(hc_tag_engines PRIVATE HC_VERIFY_TAG_SIGNATURE=$<AND:$<BOOL:${HC_PRODUCT_SIGNING}>,$<CONFIG:Release>>)
add_dependencies(hc_tag_engines hc_tag_package)
target_link_libraries(hc_tag_backend PRIVATE hc_tag_engines)
if(BUILD_TESTING AND NOT HC_PRODUCT_SIGNING AND DEFINED ENV{HC_TAG_XMP_FIXTURE_DLL})
    file(REAL_PATH "$ENV{HC_TAG_XMP_FIXTURE_DLL}" HC_TAG_XMP_TEST_PATH)
    file(SHA256 "${HC_TAG_XMP_TEST_PATH}" HC_TAG_XMP_TEST_SHA)
    target_compile_definitions(hc_tag_engines PRIVATE HC_TAG_XMP_TEST_SHA="${HC_TAG_XMP_TEST_SHA}"
        HC_TAG_XMP_TEST_PATH="${HC_TAG_XMP_TEST_PATH}")
endif()
add_subdirectory(HyperCommander)
include(cmake/VideoPlayer.cmake)
target_link_libraries(HyperCommander PRIVATE hc_tag_engines)
target_link_libraries(HyperCommanderAdmin PRIVATE hc_registry_core)
foreach(HC_UPDATE_ENTRY IN ITEMS HyperCommander HyperCommanderAdmin HyperEditor)
    target_sources(${HC_UPDATE_ENTRY} PRIVATE "${PROJECT_SOURCE_DIR}/cmake/updateLongPaths.manifest")
endforeach()
add_dependencies(HyperCommander hc-search-index hc-indexd HyperCommanderAdmin)
if(TARGET hc_smb_tests)
    target_link_libraries(hc_smb_tests PRIVATE hc_tag_engines)
    add_dependencies(hc_smb_tests hc-search-index)
endif()

option(HC_BUILD_EPUB_POC "Build developer-only EPUB P0 validation tools" OFF)
option(HC_BUILD_EPUB_PRODUCT "Build authenticated EPUB product helper candidate" OFF)
if(HC_BUILD_EPUB_POC OR HC_BUILD_EPUB_PRODUCT)
    add_subdirectory(tools/epub)
endif()
if(BUILD_TESTING)
    # Windows QStandardPaths는 격리한 LOCALAPPDATA를 무시한다. SOURCE 속성이므로 BUILD_TESTING=ON
    # 검증 트리의 제품(HyperEditor · HyperViewer)도 시험 TEMP 캐시를 쓴다.
    # 배포 프리셋 vc2026-release · vc2026-local-release는 BUILD_TESTING=OFF다.
    set_property(SOURCE UniqueLibs/document/documentViewPane.cpp UniqueLibs/document/documentWebProcess.cpp
        DIRECTORY HyperEditor APPEND PROPERTY COMPILE_DEFINITIONS HC_TEST_DOCUMENT_CACHE)
    # 격리된 HyperViewer 자식도 UI 시험 창과 같은 배율에서 검증한다.
    set_property(SOURCE pluginHost/pluginProcess.cpp DIRECTORY pluginHost APPEND PROPERTY COMPILE_DEFINITIONS HC_TEST_VIEWER_SCALE)
    set_property(SOURCE HyperCommanderBuiltInPlugin/HyperViewer/viewerHostBridge.cpp
        DIRECTORY HyperCommanderBuiltInPlugin/HyperViewer APPEND PROPERTY COMPILE_DEFINITIONS HC_TEST_DOCUMENT_CACHE)
    add_subdirectory(tests)
    add_subdirectory(tests/remote)
    add_subdirectory(tests/git)
    add_subdirectory(tests/books)
elseif(HC_BUILD_CONTENT_BENCH)
    add_subdirectory(tests/contentBench)
endif()
add_subdirectory(HyperCompare)
add_subdirectory(HyperSearch)
add_dependencies(HyperCommander HyperSearch)
if(BUILD_TESTING)
    include(cmake/TestGroups.cmake)
    hc_finalize_test_groups()
endif()
if(HC_BUILD_INSPECTOR OR HC_ENABLE_INSPECTOR_PROBE)
    add_subdirectory(HyperInspector)
endif()
hc_finalize_qt_deployment()
add_dependencies(HyperCommander hc_tag_notices)
add_dependencies(hc_deploy hc_hyperssh_package hc_tag_package hc_tag_notices hc_iso_package hc_hyperviewer_package
    hc_image_upscale_package)
if(CMAKE_GENERATOR MATCHES "Visual Studio")
    # Build the maintained .vcxproj, not the generated CMake project. Keep its
    # objects, output, and CMake-built dependencies separate from normal builds.
    add_custom_target(hc_native_vs_product
        COMMAND "${CMAKE_VS_MSBUILD_COMMAND}" "${PROJECT_SOURCE_DIR}/HyperCommander.sln"
            /t:Build "/p:Configuration=$<CONFIG>" /p:Platform=x64 /m:4 /p:CL_MPCount=4
            "/p:QtInstall=$<TARGET_FILE_DIR:Qt6::Core>/.."
            "/p:OutDir=${CMAKE_BINARY_DIR}/native-vs/$<CONFIG>/"
            "/p:IntDir=${CMAKE_BINARY_DIR}/native-vs-obj/$<CONFIG>/"
            "/p:HcNativePluginBuild=${CMAKE_BINARY_DIR}/native-vs-dependencies/$<CONFIG>"
        USES_TERMINAL VERBATIM)
endif()

# Keep the statically linked style's license beside both deployment entry points.
add_custom_command(TARGET hc_deploy POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory
        "$<TARGET_FILE_DIR:HyperCommander>/Licenses/waterColorStyle"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${PROJECT_SOURCE_DIR}/externalLibs/waterColorStyle/LICENSE"
        "$<TARGET_FILE_DIR:HyperCommander>/Licenses/waterColorStyle/LICENSE"
    VERBATIM)
# Both deployment entry points consume the same hashed runtime inventory.
if((HC_ENABLE_INSPECTOR_PROBE OR HC_BUILD_INSPECTOR) AND NOT HC_LOCAL_INSTALL)
    install(CODE "message(FATAL_ERROR \"Do not install inspector builds\")")
    return()
endif()
add_custom_target(hc_product_inventory ALL
    COMMAND "${CMAKE_COMMAND}" "-DSOURCE=$<TARGET_FILE_DIR:HyperCommander>" "-DCONFIG=$<CONFIG>"
        "-DRHWP_SOURCE=${HC_RHWP_PRODUCT_RUNTIME_DIRECTORY}"
        "-DRHWP_PIN=${HC_RHWP_APPROVED_INVENTORY_SHA256}"
        "-DEPUB_SOURCE=${HC_EPUB_PRODUCT_RUNTIME_DIRECTORY}"
        "-DEPUB_PIN=${HC_EPUB_APPROVED_INVENTORY_SHA256}"
        "-DEPUB_PYTHON=${HC_EPUB_PYTHON_EXECUTABLE}"
        "-DEXIFTOOL_PINS=${HC_EXIFTOOL_PINS}"
        "-DHC_LOCAL_INSTALL=${HC_LOCAL_INSTALL}"
        "-DHC_VIEWER=$<TARGET_FILE:HyperViewer>"
        "-DPRODUCT_VERSION=${HC_PRODUCT_VERSION}"
        ${HC_PACKAGE_SIGN_ARGS}
        -P "${PROJECT_SOURCE_DIR}/cmake/GenerateProductInventory.cmake"
    DEPENDS hc_deploy VERBATIM)
if(HC_LOCAL_INSTALL)
    add_dependencies(hc_product_inventory HyperInspector)
    return()
endif()
if(TARGET hc_check)
    add_dependencies(hc_check hc_product_inventory)
endif()
configure_file(cmake/InstallProductInventory.cmake.in "${CMAKE_BINARY_DIR}/InstallProductInventory.cmake" @ONLY)
install(SCRIPT "${CMAKE_BINARY_DIR}/InstallProductInventory.cmake" COMPONENT Runtime)
add_custom_target(hc_portable_package
    COMMAND "${CMAKE_COMMAND}" "-DSOURCE=${PROJECT_SOURCE_DIR}"
        "-DROOT=$<TARGET_FILE_DIR:HyperCommander>" "-DOUTPUT=${CMAKE_BINARY_DIR}/packages/$<CONFIG>"
        "-DVERSION=${HC_PRODUCT_VERSION}" "-DSYMBOLS=${CMAKE_BINARY_DIR}/hc-symbols-$<CONFIG>.txt"
        -P "${PROJECT_SOURCE_DIR}/cmake/PackagePortable.cmake"
    DEPENDS hc_product_inventory USES_TERMINAL VERBATIM)
if(MSVC)
    set(HC_SYMBOL_FILES "")
    foreach(HC_SYMBOL_TARGET IN ITEMS HyperCommander HyperCommanderAdmin HyperEditor HyperViewer HyperCompare HyperCompareCli HyperSearch
            hc-plugin-host-x64 hc-plugin-inspect hc-search-index hc-indexd HyperCommanderUpdater hc_iso_core hc_isoimage_wcx hc_sevenzip_core)
        string(APPEND HC_SYMBOL_FILES "$<TARGET_PDB_FILE:${HC_SYMBOL_TARGET}>\n")
    endforeach()
    file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/hc-symbols-$<CONFIG>.txt" CONTENT "${HC_SYMBOL_FILES}")
endif()
