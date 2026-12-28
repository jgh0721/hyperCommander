option(HC_ENABLE_LOCAL_TEST_TOOLS "Register tests using untracked local PowerShell tools" OFF)
# Opting in must not silently lose coverage on a clean checkout.
if(HC_ENABLE_LOCAL_TEST_TOOLS)
    foreach(HC_TOOL IN ITEMS Test-ViewerSurface.ps1 Test-QtitanCompatibility.ps1 Test-SourceInventory.ps1 Test-AppStartup.ps1 Test-DeployedRuntime.ps1)
        if(NOT EXISTS "${PROJECT_SOURCE_DIR}/tools/${HC_TOOL}")
            message(FATAL_ERROR "Local validation requires tools/${HC_TOOL}; disable HC_ENABLE_LOCAL_TEST_TOOLS for portable tests")
        endif()
    endforeach()
    if(HC_BUILD_SMB_TESTS AND NOT EXISTS "${PROJECT_SOURCE_DIR}/tools/Invoke-LocalUiTests.ps1")
        message(FATAL_ERROR "SMB/UI validation requires tools/Invoke-LocalUiTests.ps1")
    endif()
endif()

add_subdirectory(workspace)

function(hc_add_tag_test Target Source Test)
    qt_add_executable(${Target} ${Source}.cpp ${Source}.hpp)
    target_include_directories(${Target} PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs" "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin")
    target_precompile_headers(${Target} PRIVATE stdafx.h)
    target_compile_options(${Target} PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
    target_link_libraries(${Target} PRIVATE Qt6::Test Qt6::Core)
    add_test(NAME hc.${Test} COMMAND ${Target})
    set_tests_properties(hc.${Test} PROPERTIES TIMEOUT 60)
    hc_enable_qt_deployment(${Target} TEST ${ARGN})
endfunction()
hc_add_tag_test(hc_rule_tests tstRule rule)
target_sources(hc_rule_tests PRIVATE ../UniqueLibs/automation/ruleDocument.cpp ../UniqueLibs/automation/ruleRunner.cpp ../UniqueLibs/meta/companionPlanner.cpp
    ../UniqueLibs/automation/planExecutor.cpp ../UniqueLibs/meta/safeTagWriter.cpp ../UniqueLibs/jobs/fileJobService.cpp
    ../UniqueLibs/nativeWritableStorage.cpp ../UniqueLibs/storageProviders.cpp ../commonLibs/operations/fileOperation.cpp)
target_link_libraries(hc_rule_tests PRIVATE hc_tag_engines Advapi32 Shell32 Ole32)
target_link_libraries(hc_rule_tests PRIVATE hc_script_runtime hc_tag_fields Qt6::Concurrent hc_viewer_qt)
add_dependencies(hc_rule_tests hc-plugin-host-x64 hc_tag_core_tests)
set_tests_properties(hc.rule PROPERTIES TIMEOUT 300)
hc_add_tag_test(hc_companion_tests tstCompanion companion)
target_sources(hc_companion_tests PRIVATE ../UniqueLibs/meta/companionPlanner.cpp ../UniqueLibs/meta/companionJob.cpp
    ../UniqueLibs/nativeWritableStorage.cpp ../UniqueLibs/storageProviders.cpp ../commonLibs/operations/fileOperation.cpp)
target_link_libraries(hc_companion_tests PRIVATE hc_viewer_qt Qt6::Concurrent Advapi32 Shell32 Ole32)
hc_add_tag_test(hc_recycle_tests tstRecycleBin recycle_bin)
target_sources(hc_recycle_tests PRIVATE ../UniqueLibs/recycle/recycleBin.cpp ../UniqueLibs/recycle/recycleProvider.cpp ../UniqueLibs/nativeFileElevation.cpp
    ../UniqueLibs/nativeWritableStorage.cpp ../UniqueLibs/storageProviders.cpp ../commonLibs/operations/fileOperation.cpp)
target_link_libraries(hc_recycle_tests PRIVATE hc_viewer_qt Qt6::Concurrent Advapi32 Shell32 Ole32)
hc_add_tag_test(hc_file_job_service_tests tstFileJobService file_job_service PLUGINS)
target_sources(hc_file_job_service_tests PRIVATE ../UniqueLibs/jobs/fileJobService.cpp
    ../UniqueLibs/nativeWritableStorage.cpp ../UniqueLibs/storageProviders.cpp ../commonLibs/operations/fileOperation.cpp)
target_link_libraries(hc_file_job_service_tests PRIVATE hc_viewer_qt Qt6::Concurrent Advapi32 Shell32 Ole32)
hc_add_tag_test(hc_tag_online_tests tstTagOnline tag_online PLUGINS)
target_sources(hc_tag_online_tests PRIVATE ../UniqueLibs/tag/online/servicePolicy.cpp
    ../UniqueLibs/tag/online/workExport.cpp
    ../UniqueLibs/tag/online/musicBrainz.cpp
    ../UniqueLibs/tag/online/lyricsLookup.cpp
    ../UniqueLibs/tag/online/lookupClient.cpp ../UniqueLibs/meta/tagCredentials.cpp)
target_compile_definitions(hc_tag_online_tests PRIVATE HC_TAG_VERSION="${HC_PRODUCT_VERSION}"
    HC_TAG_MUSICBRAINZ=0 HC_TAG_ACOUSTID=0 HC_TAG_COVERART=0 HC_TAG_DISCOGS=0
    HC_TAG_TMDB=0 HC_TAG_TVDB=0 HC_TAG_KMDB=0 HC_TAG_PLEX=0 HC_TAG_LRCLIB=0 HC_TAG_KMAS=0 HC_TAG_YES24=0)
target_link_libraries(hc_tag_online_tests PRIVATE Qt6::Gui hc_tag_fingerprint hc_tag_fields crypt32 Qt6::Network Qt6::Concurrent)
hc_add_tag_test(hc_tag_settings_tests tstTagSettings tag_settings)
add_dependencies(hc_tag_settings_tests hc_tag_translation)
target_sources(hc_tag_settings_tests PRIVATE ../UniqueLibs/meta/tagCredentials.cpp)
target_link_libraries(hc_tag_settings_tests PRIVATE hc_tag_fields crypt32)
target_include_directories(hc_tag_settings_tests PRIVATE "${PROJECT_SOURCE_DIR}/HyperCommander")
hc_add_tag_test(hc_tag_host_tests tstTagHost tag_host)
target_link_libraries(hc_tag_host_tests PRIVATE hc_tag_fields)
add_dependencies(hc_tag_host_tests hc-plugin-host-x64 hc_tag_core_tests)
hc_add_tag_test(hc_tag_columns_tests tstTagColumns tag_columns)
target_link_libraries(hc_tag_columns_tests PRIVATE hc_tag_fields Qt6::Concurrent hc_viewer_qt)
add_dependencies(hc_tag_columns_tests hc-plugin-host-x64 hc_tag_core_tests)
set_tests_properties(hc.tag_columns PROPERTIES TIMEOUT 180)
hc_add_tag_test(hc_tag_perf_tests tstTagPerf tag_perf)
target_link_libraries(hc_tag_perf_tests PRIVATE hc_tag_fields)
add_dependencies(hc_tag_perf_tests hc-plugin-host-x64 hc_tag_core_tests)
set_tests_properties(hc.tag_perf PROPERTIES TIMEOUT 600)
hc_add_tag_test(hc_index_props_tests tstIndexProps index_props)
set(HC_INDEX_FIXTURE_SOURCES compat/sdk2.cpp compat/sdk3.cpp indexServer.cpp segment/nameIndex.cpp
    content/contentNames.cpp collect/directoryCollector.cpp collect/mftCollector.cpp indexCatalog.cpp
    volumeView.cpp journal/changeJournal.cpp journal/directoryWatch.cpp service/servicePipe.cpp
    service/queryAccess.cpp service/bridgeLauncher.cpp)
list(TRANSFORM HC_INDEX_FIXTURE_SOURCES PREPEND "${PROJECT_SOURCE_DIR}/HyperIndexer/")
target_sources(hc_index_props_tests PRIVATE ${HC_INDEX_FIXTURE_SOURCES})
target_include_directories(hc_index_props_tests PRIVATE "${PROJECT_SOURCE_DIR}/HyperIndexer")
target_link_libraries(hc_index_props_tests PRIVATE Qt6::Network hc_index_content hc_index_storage
    hc_index_segments hc_system advapi32 shell32 ole32 wtsapi32 userenv)
add_dependencies(hc_index_props_tests hc-indexd hc_tag_core_tests)
set_tests_properties(hc.index_props PROPERTIES TIMEOUT 120)
hc_add_tag_test(hc_meta_composite_tests tstMetaComposite meta_composite)
target_link_libraries(hc_meta_composite_tests PRIVATE hc_tag_fields Qt6::Concurrent)
add_dependencies(hc_meta_composite_tests hc-plugin-host-x64 hc_tag_core_tests)
hc_add_tag_test(hc_meta_service_tests tstMetaService meta_service)
target_link_libraries(hc_meta_service_tests PRIVATE hc_tag_fields Qt6::Concurrent)
add_dependencies(hc_meta_service_tests hc-plugin-host-x64 hc_tag_core_tests)
hc_add_tag_test(hc_tag_write_tests tstTagWrite tag_write)
hc_add_tag_test(hc_tag_ui_tests tstTagUi tag_ui PLUGINS)
target_sources(hc_tag_ui_tests PRIVATE ../UniqueLibs/tag/tagGridModel.cpp ../UniqueLibs/tag/tagForm.cpp)
target_link_libraries(hc_tag_ui_tests PRIVATE hc_tag_fields Fm::widgets Qt6::Widgets Qt6::Concurrent)
hc_add_tag_test(hc_tag_roundtrip_tests tstTagRoundtrip tag_roundtrip)
hc_add_tag_test(hc_component_tests tstComponent component)
target_link_libraries(hc_component_tests PRIVATE hc_tag_engines)
hc_add_tag_test(hc_tag_exiftool_tests tstTagExifTool tag_exiftool)
target_link_libraries(hc_tag_exiftool_tests PRIVATE hc_tag_engines)
target_link_libraries(hc_tag_write_tests PRIVATE hc_tag_engines)
target_link_libraries(hc_tag_roundtrip_tests PRIVATE hc_tag_engines)
foreach(WriterTest IN ITEMS hc_tag_write_tests hc_tag_roundtrip_tests hc_tag_exiftool_tests)
    target_sources(${WriterTest} PRIVATE ../UniqueLibs/meta/safeTagWriter.cpp ../UniqueLibs/jobs/fileJobService.cpp
    ../UniqueLibs/nativeWritableStorage.cpp ../UniqueLibs/storageProviders.cpp ../commonLibs/operations/fileOperation.cpp)
    target_link_libraries(${WriterTest} PRIVATE hc_tag_fields hc_viewer_qt Qt6::Concurrent Advapi32 Shell32 Ole32)
    target_compile_definitions(${WriterTest} PRIVATE HC_TAG_WRITE_TEST)
    add_dependencies(${WriterTest} hc-plugin-host-x64 hc_tag_core_tests)
endforeach()
set_tests_properties(hc.tag_roundtrip hc.tag_write hc.tag_exiftool PROPERTIES TIMEOUT 300)
hc_add_tag_test(hc_meta_journal_tests tstMetaJournal meta_journal)
target_link_libraries(hc_meta_journal_tests PRIVATE hc_tag_fields)
target_link_libraries(hc_file_job_service_tests PRIVATE hc_tag_fields)
hc_add_tag_test(hc_meta_store_tests tstMetaStore meta_store)
target_link_libraries(hc_meta_store_tests PRIVATE hc_tag_fields)
hc_add_tag_test(hc_tag_core_tests tstTagCore tag_core)
target_link_libraries(hc_tag_core_tests PRIVATE ole32)
add_dependencies(hc_tag_core_tests hc_tag_package)
add_custom_command(TARGET hc_tag_core_tests POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/data/tags"
        "$<TARGET_FILE_DIR:hc_tag_core_tests>/tag-data" VERBATIM)
hc_add_tag_test(hc_tag_heif_tests tstTagHeif tag_heif)
target_link_libraries(hc_tag_heif_tests PRIVATE hc_tag_heif)
qt_add_library(hc_tag_incompatible SHARED tagIncompatible.cpp)
target_link_libraries(hc_tag_incompatible PRIVATE Qt6::Core)
target_include_directories(hc_tag_incompatible PRIVATE "${PROJECT_SOURCE_DIR}/commonLibs" "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin")
target_link_libraries(hc_tag_heif_tests PRIVATE hc_system)
add_dependencies(hc_tag_heif_tests hc_tag_package hc_tag_incompatible)
add_custom_command(TARGET hc_tag_heif_tests POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:hc_tag_heif_tests>/tag-fixtures"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/data/tags/extra/sample.heic"
        "${CMAKE_CURRENT_SOURCE_DIR}/data/tags/extra/sample.avif" "$<TARGET_FILE_DIR:hc_tag_heif_tests>/tag-fixtures"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:hc_tag_incompatible>" "$<TARGET_FILE_DIR:hc_tag_heif_tests>/tag-fixtures"
    VERBATIM)
hc_add_tag_test(hc_tag_smoke_tests tstTagSmoke tag_smoke)
target_link_libraries(hc_tag_smoke_tests PRIVATE hc_tag_fields hc_viewer_qt Qt6::Concurrent)
add_dependencies(hc_tag_smoke_tests hc-plugin-host-x64)
add_custom_command(TARGET hc_tag_smoke_tests POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:hc_tag_smoke_tests>/tag-fixtures"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/data/tags/core/sample.mp3"
        "${CMAKE_CURRENT_SOURCE_DIR}/data/tags/core/sample.jpg" "$<TARGET_FILE_DIR:hc_tag_smoke_tests>/tag-fixtures"
    VERBATIM)
hc_add_tag_test(hc_meta_contract_tests tstMetaContract meta_contract)
hc_add_tag_test(hc_tag_fixture_tests tstTagFixture tag_fixture)
target_compile_definitions(hc_tag_fixture_tests PRIVATE HC_TAG_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data/tags")
hc_add_tag_test(hc_tag_deps_tests tstTagDeps tag_deps)
target_link_libraries(hc_tag_deps_tests PRIVATE hc_tag_deps)
list(JOIN HC_TAG_NOTICES "|" TagNoticeNames)
target_compile_definitions(hc_tag_deps_tests PRIVATE
    HC_ZEN_VERSION="$<TARGET_PROPERTY:zen,VERSION>"
    HC_TAG_CMAKE="${CMAKE_COMMAND}" HC_TAG_NOTICES="${TagNoticeNames}"
    HC_TAG_RUNTIME="$<TARGET_FILE_DIR:hc_tag_deps_tests>"
    HC_TAG_NOTICE_SCRIPT="${PROJECT_SOURCE_DIR}/cmake/TagNotices.cmake")

qt_add_executable(hc_update_tests tstPortableUpdate.cpp)
target_sources(hc_update_tests PRIVATE "${PROJECT_SOURCE_DIR}/cmake/updateLongPaths.manifest")
target_link_libraries(hc_update_tests PRIVATE hc_update_qt)
target_compile_options(hc_update_tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
add_test(NAME hc.update.contract COMMAND hc_update_tests contract)
set_tests_properties(hc.update.contract PROPERTIES TIMEOUT 30)
add_test(NAME hc.update.transactions COMMAND hc_update_tests transactions "${CMAKE_CURRENT_BINARY_DIR}")
set_tests_properties(hc.update.transactions PROPERTIES TIMEOUT 60)
# Signed carriers exist only in a signed Release product tree.
add_test(NAME hc.update.promotion COMMAND hc_update_tests promotion "${CMAKE_CURRENT_BINARY_DIR}" "$<TARGET_FILE_DIR:HyperCommander>" CONFIGURATIONS Release)
set_tests_properties(hc.update.promotion PROPERTIES TIMEOUT 120)
hc_enable_qt_deployment(hc_update_tests TEST)
qt_add_executable(hc_update_service_tests tstUpdateService.cpp)
target_sources(hc_update_service_tests PRIVATE "${PROJECT_SOURCE_DIR}/cmake/updateLongPaths.manifest")
target_link_libraries(hc_update_service_tests PRIVATE hc_update_qt hc_hypersearch_instance Qt6::Network)
target_compile_options(hc_update_service_tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
add_test(NAME hc.update.search_restart COMMAND hc_update_service_tests --search-restart)
set_tests_properties(hc.update.search_restart PROPERTIES TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_test(NAME hc.update.close_retry COMMAND hc_update_service_tests --close-retry)
set_tests_properties(hc.update.close_retry PROPERTIES TIMEOUT 15 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
hc_enable_qt_deployment(hc_update_service_tests TEST PLUGINS)

find_package(Qt6 6.12 REQUIRED COMPONENTS Test)
add_subdirectory(remote/vt)
add_subdirectory(remote/terminal)
add_subdirectory(remote/conpty)
add_subdirectory(contentBench)
find_package(Qt6 6.12.1 REQUIRED COMPONENTS ZlibPrivate)
qt_add_executable(hc_index_tests tstIndex.cpp tstContentExtract.cpp tstContentExtract.hpp tstContentIndex.cpp tstContentIndex.hpp ../HyperIndexer/segment/nameIndex.cpp ../HyperIndexer/content/contentNames.cpp
    ../HyperIndexer/journal/changeJournal.cpp ../HyperIndexer/collect/directoryCollector.cpp ../HyperIndexer/volumeView.cpp
    ../HyperIndexer/collect/mftCollector.cpp
    # 폴더 변경 증분 반영 검증(tstFolderDelta): IndexCatalog를 시험 프로세스 안에서 돌려 공개 동작을 새 구축과 비교한다.
    tstFolderDelta.cpp tstFolderDelta.hpp ../HyperIndexer/indexCatalog.cpp ../HyperIndexer/indexCatalog.hpp ../HyperIndexer/journal/directoryWatch.cpp
    # 서비스 질의 권한 판정(serviceQueryResourceAttribute): 리소스 특성 ACE·목록 거부 폴더를 실제 토큰으로 판정한다.
    ../HyperIndexer/service/queryAccess.cpp ../HyperIndexer/service/queryAccess.hpp)
target_include_directories(hc_index_tests PRIVATE "${PROJECT_SOURCE_DIR}/HyperIndexer")
# Qt6::ZlibPrivate: 시험이 HWP 본문을 raw deflate로 직접 만든다. hc_epub_package: ZIP 픽스처(StoredZipWriter).
target_link_libraries(hc_index_tests PRIVATE Qt6::Core Qt6::Network Qt6::Test Qt6::ZlibPrivate hc_index_content hc_index_storage hc_index_segments hc_content_oracle hc_epub_package hc_system advapi32 shell32 ole32 uuid)
hc_add_content_fixture(hc_index_tests)
target_compile_options(hc_index_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_index_tests hc-indexd)
add_test(NAME hc.index COMMAND hc_index_tests)
# 폴더 변경 무작위 시험(기본 규모 약 1분)을 더해 60 s를 넘는다.
set_tests_properties(hc.index PROPERTIES TIMEOUT 240)
hc_enable_qt_deployment(hc_index_tests TEST PLUGINS)
qt_add_executable(hc_registry_core_tests tstRegistryCore.cpp tstRegistryCore.hpp)
target_include_directories(hc_registry_core_tests PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs" "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin")
target_precompile_headers(hc_registry_core_tests PRIVATE "${PROJECT_SOURCE_DIR}/commonLibs/system/registry/stdafx.h")
target_compile_options(hc_registry_core_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_registry_core_tests PRIVATE hc_registry_core hc_system Qt6::Test advapi32)
add_test(NAME hc.registry.core COMMAND hc_registry_core_tests)
set_tests_properties(hc.registry.core PROPERTIES TIMEOUT 45 RUN_SERIAL TRUE)
hc_enable_qt_deployment(hc_registry_core_tests TEST)
qt_add_executable(hc_registry_session_tests tstRegistrySession.cpp tstRegistrySession.hpp registry/fakeRegistryBackend.hpp)
target_include_directories(hc_registry_session_tests PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs" "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin")
target_precompile_headers(hc_registry_session_tests PRIVATE "${PROJECT_SOURCE_DIR}/commonLibs/system/registry/stdafx.h")
target_compile_options(hc_registry_session_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_registry_session_tests PRIVATE hc_registry_transactions hc_file_locks Qt6::Test advapi32)
add_test(NAME hc.registry.session COMMAND hc_registry_session_tests)
set_tests_properties(hc.registry.session PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
hc_enable_qt_deployment(hc_registry_session_tests TEST)
qt_add_executable(hc_registry_editor_tests tstRegistryEditors.cpp tstRegistryEditors.hpp)
target_include_directories(hc_registry_editor_tests PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs" "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin")
target_precompile_headers(hc_registry_editor_tests PRIVATE "${PROJECT_SOURCE_DIR}/commonLibs/system/registry/stdafx.h")
target_compile_options(hc_registry_editor_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_registry_editor_tests PRIVATE hc_registry_editors Qt6::Test)
add_test(NAME hc.registry.editors COMMAND hc_registry_editor_tests)
set_tests_properties(hc.registry.editors PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
hc_enable_qt_deployment(hc_registry_editor_tests TEST PLUGINS)
qt_add_executable(hc_registry_model_tests tstRegistryModels.cpp tstRegistryModels.hpp)
target_include_directories(hc_registry_model_tests PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs" "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin")
target_precompile_headers(hc_registry_model_tests PRIVATE "${PROJECT_SOURCE_DIR}/commonLibs/system/registry/stdafx.h")
target_compile_options(hc_registry_model_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_registry_model_tests PRIVATE hc_registry_models Qt6::Test Qt6::Gui)
add_test(NAME hc.registry.models COMMAND hc_registry_model_tests)
set_tests_properties(hc.registry.models PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
hc_enable_qt_deployment(hc_registry_model_tests TEST PLUGINS)
qt_add_executable(hc_viewer_dispatcher_tests viewerRuntime/tstViewerUiDispatcher.cpp ../pluginHost/viewerUiDispatcher.cpp)
target_include_directories(hc_viewer_dispatcher_tests PRIVATE "${PROJECT_SOURCE_DIR}")
target_compile_options(hc_viewer_dispatcher_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_viewer_dispatcher_tests PRIVATE Qt6::Widgets Qt6::Test user32 advapi32 dbghelp)
add_test(NAME hc.viewer_dispatcher COMMAND hc_viewer_dispatcher_tests nativeAndQtLoops deferredDeleteAndLostWake floodAndQuit)
set_tests_properties(hc.viewer_dispatcher PROPERTIES TIMEOUT 15 RUN_SERIAL TRUE)
hc_enable_qt_deployment(hc_viewer_dispatcher_tests TEST PLUGINS)
qt_add_executable(hc_password_tests tstPasswords.cpp)
target_link_libraries(hc_password_tests PRIVATE hc_passwords Qt6::Test Qt6::Concurrent Fm::style Fm::widgets)
target_include_directories(hc_password_tests PRIVATE ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_compile_options(hc_password_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_precompile_headers(hc_password_tests PRIVATE stdafx.h)
add_test(NAME hc.passwords COMMAND hc_password_tests)
set_tests_properties(hc.passwords PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
hc_enable_qt_deployment(hc_password_tests TEST PLUGINS)
qt_add_executable(hc_plugin_management_tests tstPluginManagement.cpp
    ../UniqueLibs/qtPluginManagementPage.cpp ../UniqueLibs/qtPluginHostSettings.cpp ../UniqueLibs/nativeMaterializer.cpp)
target_include_directories(hc_plugin_management_tests PRIVATE "${PROJECT_SOURCE_DIR}")
target_link_libraries(hc_plugin_management_tests PRIVATE hc_viewer_qt hc_archive_creation Qt6::Widgets Qt6::Concurrent Qt6::Test Qt6::CorePrivate Fm::widgets)
target_compile_options(hc_plugin_management_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_test(NAME hc.plugin_management COMMAND hc_plugin_management_tests)
add_dependencies(hc_plugin_management_tests hc_wcx_fixture hc_wlx_fixture hc_wlx_sdk_fixture hc_sevenzip_package hc-plugin-host-x64)
set_tests_properties(hc.plugin_management PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
hc_enable_qt_deployment(hc_plugin_management_tests TEST PLUGINS)
qt_add_executable(hc_batch_rename_tests tstBatchRename.cpp)
target_link_libraries(hc_batch_rename_tests PRIVATE hc_viewer_qt Qt6::Test)
target_compile_options(hc_batch_rename_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_test(NAME hc.batch_rename COMMAND hc_batch_rename_tests)
set_tests_properties(hc.batch_rename PROPERTIES TIMEOUT 180)
hc_enable_qt_deployment(hc_batch_rename_tests TEST)
qt_add_executable(hc_paged_storage_tests tstPagedStorage.cpp ../UniqueLibs/qtPagedStorage.cpp ../UniqueLibs/qtItemOutcomeStore.cpp ../UniqueLibs/qtWorkspaceState.cpp)
target_include_directories(hc_paged_storage_tests PRIVATE "${PROJECT_SOURCE_DIR}")
target_link_libraries(hc_paged_storage_tests PRIVATE hc_remote_wire Qt6::Test psapi)
target_compile_options(hc_paged_storage_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_test(NAME hc.paged_storage COMMAND hc_paged_storage_tests -o "${CMAKE_BINARY_DIR}/paged-storage-$<CONFIG>.txt,txt")
set_tests_properties(hc.paged_storage PROPERTIES TIMEOUT 600 LABELS "storage;large-list")
hc_enable_qt_deployment(hc_paged_storage_tests TEST)
qt_add_executable(hc_operation_recovery_tests tstOperationRecovery.cpp
    ../UniqueLibs/qtJobJournal.cpp ../UniqueLibs/qtDurableOutcomes.cpp ../UniqueLibs/qtPagedStorage.cpp ../UniqueLibs/qtItemOutcomeStore.cpp
    ../UniqueLibs/nativeWritableStorage.cpp ../UniqueLibs/storageProviders.cpp ../commonLibs/operations/fileOperation.cpp)
target_link_libraries(hc_operation_recovery_tests PRIVATE hc_viewer_core Qt6::Test)
target_include_directories(hc_operation_recovery_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_compile_options(hc_operation_recovery_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_test(NAME hc.operation_recovery COMMAND hc_operation_recovery_tests -o "${CMAKE_BINARY_DIR}/operation-recovery-$<CONFIG>.txt,txt")
set_tests_properties(hc.operation_recovery PROPERTIES TIMEOUT 180)
hc_enable_qt_deployment(hc_operation_recovery_tests TEST)
# Opt-in copy/move comparison; skipped unless HC_TRANSFER_BENCH_ROOT is set.
qt_add_executable(hc_file_transfer_bench_tests tstFileTransferBenchmark.cpp
    ../UniqueLibs/qtJobJournal.cpp ../UniqueLibs/qtDurableOutcomes.cpp ../UniqueLibs/qtPagedStorage.cpp ../UniqueLibs/qtItemOutcomeStore.cpp
    ../UniqueLibs/nativeWritableStorage.cpp ../UniqueLibs/storageProviders.cpp ../commonLibs/operations/fileOperation.cpp)
target_link_libraries(hc_file_transfer_bench_tests PRIVATE hc_viewer_core Qt6::Test)
target_include_directories(hc_file_transfer_bench_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_compile_options(hc_file_transfer_bench_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_test(NAME hc.file_transfer_bench COMMAND hc_file_transfer_bench_tests)
set_tests_properties(hc.file_transfer_bench PROPERTIES TIMEOUT 60 LABELS "bench")
hc_enable_qt_deployment(hc_file_transfer_bench_tests TEST)
qt_add_executable(hc_file_transfer_tests tstFileTransfer.cpp
    ../UniqueLibs/nativeWritableStorage.cpp ../UniqueLibs/storageProviders.cpp
    ../commonLibs/operations/fileOperation.cpp ../commonLibs/operations/jobScheduler.cpp)
target_include_directories(hc_file_transfer_tests PRIVATE ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_compile_options(hc_file_transfer_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_file_transfer_tests PRIVATE Qt6::Test Advapi32 Shell32 Ole32)
add_test(NAME hc.file_transfer COMMAND hc_file_transfer_tests)
set_tests_properties(hc.file_transfer PROPERTIES TIMEOUT 180)
hc_enable_qt_deployment(hc_file_transfer_tests TEST)
qt_add_executable(hc_lua_tests tstLuaRuntime.cpp)
target_link_libraries(hc_lua_tests PRIVATE hc_script_runtime Qt6::Test)
target_compile_options(hc_lua_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_test(NAME hc.lua_runtime COMMAND hc_lua_tests)
set_tests_properties(hc.lua_runtime PROPERTIES TIMEOUT 30 LABELS "script;selected-runtime")
hc_enable_qt_deployment(hc_lua_tests TEST)
qt_add_executable(hc_script_api_tests tstScriptApi.cpp ../commonLibs/scripting/scriptApi.cpp)
target_link_libraries(hc_script_api_tests PRIVATE Qt6::Test)
target_compile_options(hc_script_api_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_test(NAME hc.script_api COMMAND hc_script_api_tests)
set_tests_properties(hc.script_api PROPERTIES TIMEOUT 30)
hc_enable_qt_deployment(hc_script_api_tests TEST)
qt_add_library(hc_automation_test_support STATIC
    ../commonLibs/commands/automation.cpp ../UniqueLibs/qtAutomation.cpp ../UniqueLibs/qtAutomationCompiler.cpp
    ../UniqueLibs/automation/ruleDialog.cpp ../UniqueLibs/automation/planPreview.cpp
    ../UniqueLibs/qtAutomationLibrary.cpp ../UniqueLibs/automation/ruleDocument.cpp ../UniqueLibs/automation/ruleRunner.cpp ../UniqueLibs/automation/planExecutor.cpp
    ../UniqueLibs/meta/companionPlanner.cpp ../UniqueLibs/meta/safeTagWriter.cpp ../UniqueLibs/jobs/fileJobService.cpp
    ../UniqueLibs/nativeWritableStorage.cpp ../UniqueLibs/storageProviders.cpp ../commonLibs/operations/fileOperation.cpp)
target_include_directories(hc_automation_test_support PUBLIC "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs"
    PRIVATE "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin")
target_precompile_headers(hc_automation_test_support PRIVATE stdafx.h)
target_compile_options(hc_automation_test_support PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_automation_test_support PUBLIC hc_script_editor_core hc_script_runtime Fm::widgets
    hc_tag_fields hc_tag_engines hc_viewer_qt Qt6::Concurrent Qt6::Widgets Crypt32 Advapi32 Shell32 Ole32)
hc_add_tag_test(hc_background_tests tstBackground background PLUGINS)
target_sources(hc_background_tests PRIVATE ../UniqueLibs/automation/backgroundController.cpp
    ../UniqueLibs/automation/ruleScheduler.cpp ../UniqueLibs/automation/ruleWatch.cpp
    ../UniqueLibs/qtDirectoryTracker.cpp ../UniqueLibs/qtDirectoryTracker.hpp)
target_link_libraries(hc_background_tests PRIVATE hc_automation_test_support hc_peer_ui hc_remote_client)
hc_add_tag_test(hc_script_editor_tests tstScriptEditor script_editor PLUGINS)
target_include_directories(hc_script_editor_tests PRIVATE "${PROJECT_SOURCE_DIR}/HyperEditor/src")
target_link_libraries(hc_script_editor_tests PRIVATE hc_automation_test_support hc_scintilla)
add_custom_target(hc_script_catalog_check
    COMMAND "${CMAKE_COMMAND}" -DCHECK=ON -P "${PROJECT_SOURCE_DIR}/tools/tag/GenerateScriptApi.cmake"
    VERBATIM)
add_dependencies(hc_script_editor_tests hc-plugin-host-x64 hc_tag_core_tests hc_script_catalog_check)
qt_add_executable(hc_automation_tests tstAutomation.cpp)
target_link_libraries(hc_automation_tests PRIVATE Qt6::Test hc_automation_test_support)
target_compile_options(hc_automation_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_test(NAME hc.automation COMMAND hc_automation_tests)
set_tests_properties(hc.automation PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE)
hc_enable_qt_deployment(hc_automation_tests TEST PLUGINS)
qt_add_executable(hc_search_tests
    tstSearch.cpp
    ../UniqueLibs/inputGate.cpp
    ../commonLibs/storage/search.cpp
    ../UniqueLibs/qtSearch.cpp
    ../UniqueLibs/storageProviders.cpp
)
target_include_directories(hc_search_tests PRIVATE "${PROJECT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs" "${PROJECT_SOURCE_DIR}/HyperCommander")
target_link_libraries(hc_search_tests PRIVATE Qt6::Network Qt6::Test Qt6::Widgets Qt6::Concurrent shell32 ole32 netapi32 Fm::widgets)
target_compile_options(hc_search_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_search_tests hc-search-index)
add_test(NAME hc.search COMMAND hc_search_tests)
qt_add_executable(hc_document_search_tests document/tstDocumentSearch.cpp)
target_link_libraries(hc_document_search_tests PRIVATE hc_document_search_core Qt6::Test)
target_include_directories(hc_document_search_tests PRIVATE "${PROJECT_SOURCE_DIR}/UniqueLibs/document/search/core")
target_precompile_headers(hc_document_search_tests PRIVATE "${PROJECT_SOURCE_DIR}/UniqueLibs/document/search/core/stdafx.h")
target_compile_options(hc_document_search_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_document_search_tests hc-search-index)
add_test(NAME hc.document_search COMMAND hc_document_search_tests)
set_tests_properties(hc.document_search PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
hc_enable_qt_deployment(hc_document_search_tests TEST PLUGINS)
qt_add_executable(hc_document_search_ui_tests document/tstDocumentSearchUi.cpp)
target_link_libraries(hc_document_search_ui_tests PRIVATE hc_document_widgets hc_document_search_core Qt6::Test Qt6::Concurrent Qt6::CorePrivate)
target_include_directories(hc_document_search_ui_tests PRIVATE "${PROJECT_SOURCE_DIR}/UniqueLibs/document/search/core")
target_precompile_headers(hc_document_search_ui_tests PRIVATE "${PROJECT_SOURCE_DIR}/UniqueLibs/document/search/core/stdafx.h")
target_compile_options(hc_document_search_ui_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_document_search_ui_tests hc-search-index)
hc_enable_qt_deployment(hc_document_search_ui_tests TEST PLUGINS)
add_test(NAME hc.document_search_ui COMMAND hc_document_search_ui_tests)
set_tests_properties(hc.document_search_ui PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
set_tests_properties(hc.search PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
hc_enable_qt_deployment(hc_search_tests TEST PLUGINS)
qt_add_executable(hc_workspace_tests
    tstWorkspace.cpp
    ../UniqueLibs/qtWorkspaceState.cpp
    ../UniqueLibs/qtWorkspaceState.hpp
    ../UniqueLibs/qtDirectoryTracker.cpp
    ../UniqueLibs/qtDirectoryTracker.hpp
)
target_link_libraries(hc_workspace_tests PRIVATE hc_remote_wire Qt6::Test)
target_include_directories(hc_workspace_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_compile_options(hc_workspace_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_test(NAME hc.workspace COMMAND hc_workspace_tests)
set_tests_properties(hc.workspace PROPERTIES TIMEOUT 30)
hc_enable_qt_deployment(hc_workspace_tests TEST)
qt_add_executable(hc_iso_engine_tests ../HyperCommanderBuiltInPlugin/IsoImage/tests/tstIsoEngine.cpp)
target_link_libraries(hc_iso_engine_tests PRIVATE hc_iso_core Qt6::Test)
target_compile_options(hc_iso_engine_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_test(NAME hc.iso_engine COMMAND hc_iso_engine_tests)
set_tests_properties(hc.iso_engine PROPERTIES TIMEOUT 60)
hc_enable_qt_deployment(hc_iso_engine_tests TEST)
qt_add_executable(hc_iso_provider_tests ../HyperCommanderBuiltInPlugin/IsoImage/tests/tstIsoProvider.cpp)
target_link_libraries(hc_iso_provider_tests PRIVATE hc_builtin_iso Qt6::Test)
target_compile_options(hc_iso_provider_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_iso_provider_tests hc-plugin-host-x64)
add_test(NAME hc.iso_provider COMMAND hc_iso_provider_tests -o "${CMAKE_BINARY_DIR}/iso-provider-$<CONFIG>.txt,txt")
set_tests_properties(hc.iso_provider PROPERTIES TIMEOUT 120)
hc_enable_qt_deployment(hc_iso_provider_tests TEST)
qt_add_executable(hc_iso_wcx_tests ../HyperCommanderBuiltInPlugin/IsoImage/tests/tstIsoWcx.cpp)
target_link_libraries(hc_iso_wcx_tests PRIVATE hc_builtin_iso Qt6::Test)
target_compile_options(hc_iso_wcx_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_iso_wcx_tests hc-plugin-host-x64)
add_test(NAME hc.iso_wcx COMMAND hc_iso_wcx_tests)
set_tests_properties(hc.iso_wcx PROPERTIES TIMEOUT 120)
hc_enable_qt_deployment(hc_iso_wcx_tests TEST)
qt_add_executable(hc_iso_job_tests
    ../HyperCommanderBuiltInPlugin/IsoImage/tests/tstIsoJob.cpp
    ../UniqueLibs/storageProviders.cpp
    ../UniqueLibs/nativeWritableStorage.cpp
    ../commonLibs/operations/fileOperation.cpp
)
target_include_directories(hc_iso_job_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_link_libraries(hc_iso_job_tests PRIVATE hc_builtin_iso Qt6::Test)
target_compile_options(hc_iso_job_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_iso_job_tests hc-plugin-host-x64)
add_test(NAME hc.iso_job COMMAND hc_iso_job_tests)
set_tests_properties(hc.iso_job PROPERTIES TIMEOUT 120)
hc_enable_qt_deployment(hc_iso_job_tests TEST)
find_program(HC_POWERSHELL NAMES powershell REQUIRED)
qt_add_library(hc_dopus_fixture SHARED dopusFixture.cpp)
target_include_directories(hc_dopus_fixture PRIVATE "${PROJECT_SOURCE_DIR}")
target_compile_options(hc_dopus_fixture PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_dopus_fixture PRIVATE ole32 gdi32 user32)
qt_add_executable(hc_hosted_dopus_tests tstHostedDopus.cpp ../UniqueLibs/nativeMaterializer.cpp ../UniqueLibs/storageProviders.cpp)
target_include_directories(hc_hosted_dopus_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs" "${PROJECT_SOURCE_DIR}/HyperCommander")
target_link_libraries(hc_hosted_dopus_tests PRIVATE hc_plugin_process hc_viewer_core Qt6::Test)
target_compile_options(hc_hosted_dopus_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_hosted_dopus_tests hc-plugin-host-x64 hc_dopus_fixture)
add_test(NAME hc.hosted_dopus COMMAND hc_hosted_dopus_tests)
set_tests_properties(hc.hosted_dopus PROPERTIES TIMEOUT 60)
hc_enable_qt_deployment(hc_hosted_dopus_tests TEST)
qt_add_executable(hc_dopus_viewer_tests tstDopusViewer.cpp ../UniqueLibs/nativeMaterializer.cpp)
target_link_libraries(hc_dopus_viewer_tests PRIVATE hc_viewer_qt Qt6::Test)
target_compile_options(hc_dopus_viewer_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_dopus_viewer_tests hc-plugin-host-x64 hc_dopus_fixture)
add_test(NAME hc.dopus_viewer COMMAND hc_dopus_viewer_tests)
set_tests_properties(hc.dopus_viewer PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
hc_enable_qt_deployment(hc_dopus_viewer_tests TEST PLUGINS)
if(TARGET hc_dopus_sdk)
    qt_add_executable(hc_dopus_sdk_abi_tests tstDopusSdkAbi.cpp)
    set_target_properties(hc_dopus_sdk_abi_tests PROPERTIES HC_NATIVE_EXECUTABLE ON)
    target_include_directories(hc_dopus_sdk_abi_tests PRIVATE "${PROJECT_SOURCE_DIR}")
    target_link_libraries(hc_dopus_sdk_abi_tests PRIVATE hc_dopus_sdk)
    target_compile_options(hc_dopus_sdk_abi_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
    add_test(NAME hc.dopus_sdk_abi COMMAND hc_dopus_sdk_abi_tests)
endif()
qt_add_library(hc_tc_ansi_fixture SHARED tcDataAnsiFixture.cpp)
qt_add_library(hc_tc_minimal_fixture SHARED tcDataAnsiFixture.cpp)
target_compile_definitions(hc_tc_minimal_fixture PRIVATE HC_MINIMAL_WFX=1)
qt_add_library(hc_tc_data_fixture SHARED tcDataFixture.cpp)
target_compile_options(hc_tc_data_fixture PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
qt_add_library(hc_tc_panel_fixture SHARED tcPanelFixture.cpp)
target_compile_options(hc_tc_panel_fixture PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
qt_add_executable(hc_hosted_data_tests tstHostedData.cpp ../UniqueLibs/nativeWritableStorage.cpp ../commonLibs/operations/fileOperation.cpp ../UniqueLibs/nativeMaterializer.cpp ../UniqueLibs/storageProviders.cpp ../UniqueLibs/qtJobJournal.cpp
    ../UniqueLibs/qtDurableOutcomes.cpp ../UniqueLibs/qtPagedStorage.cpp ../UniqueLibs/qtItemOutcomeStore.cpp)
target_include_directories(hc_hosted_data_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_link_libraries(hc_hosted_data_tests PRIVATE Advapi32 Shell32 Ole32 hc_plugin_process hc_viewer_core Qt6::Test)
target_compile_options(hc_hosted_data_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_hosted_data_tests hc-plugin-host-x64 hc_tc_data_fixture hc_tc_ansi_fixture hc_tc_minimal_fixture)
add_test(NAME hc.hosted_data COMMAND hc_hosted_data_tests)
set_tests_properties(hc.hosted_data PROPERTIES TIMEOUT 60)
hc_enable_qt_deployment(hc_hosted_data_tests TEST)
qt_add_executable(hc_wlx_detection_tests tstWlxDetection.cpp)
target_link_libraries(hc_wlx_detection_tests PRIVATE hc_plugin_process Qt6::Test)
target_compile_options(hc_wlx_detection_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_test(NAME hc.wlx_detection COMMAND hc_wlx_detection_tests)
set_tests_properties(hc.wlx_detection PROPERTIES TIMEOUT 30)
hc_enable_qt_deployment(hc_wlx_detection_tests TEST)
qt_add_executable(hc_viewer_tests
    tstViewer.cpp
    ../UniqueLibs/storageProviders.cpp
    ../UniqueLibs/wcxStorage.cpp
    ../UniqueLibs/nativeMaterializer.cpp
)
target_include_directories(hc_viewer_tests PRIVATE ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_compile_options(hc_viewer_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_viewer_tests PRIVATE Qt6::Test hc_viewer_qt hc_wcx_backend)
add_test(NAME hc.viewer COMMAND hc_viewer_tests)
set_tests_properties(hc.viewer PROPERTIES TIMEOUT 60)
hc_enable_qt_deployment(hc_viewer_tests TEST PLUGINS)
qt_add_executable(hc_viewer_surface_tests tstViewerSurface.cpp)
target_include_directories(hc_viewer_surface_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(hc_viewer_surface_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_viewer_surface_tests PRIVATE hc_viewer_qt Fm::style Qt6::Test)
if(HC_ENABLE_LOCAL_TEST_TOOLS AND EXISTS "${PROJECT_SOURCE_DIR}/tools/Test-ViewerSurface.ps1")
    add_test(NAME hc.viewer_surface COMMAND "${HC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
        -File "${PROJECT_SOURCE_DIR}/tools/Test-ViewerSurface.ps1"
        -Executable "$<TARGET_FILE:hc_viewer_surface_tests>" -Dpr 1)
    set_tests_properties(hc.viewer_surface PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
    add_test(NAME hc.viewer_surface150 COMMAND "${HC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
        -File "${PROJECT_SOURCE_DIR}/tools/Test-ViewerSurface.ps1"
        -Executable "$<TARGET_FILE:hc_viewer_surface_tests>" -Dpr 1.5)
    set_tests_properties(hc.viewer_surface150 PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
endif()
hc_enable_qt_deployment(hc_viewer_surface_tests TEST PLUGINS)
if(NOT TARGET hc_wcx_fixture)
    qt_add_library(hc_wcx_fixture SHARED wcxFixture.cpp)
    target_include_directories(hc_wcx_fixture PRIVATE ${PROJECT_SOURCE_DIR})
    target_compile_options(hc_wcx_fixture PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
    set_target_properties(hc_wcx_fixture PROPERTIES SUFFIX ".wcx64")
endif()
add_dependencies(hc_viewer_tests hc_wcx_fixture)
qt_add_executable(hc_plugin_tests tstPluginManifest.cpp)
target_link_libraries(hc_plugin_tests PRIVATE hc_plugin_manifest Qt6::Test)
target_compile_options(hc_plugin_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_plugin_tests hc_wcx_fixture hc-plugin-inspect)
add_test(NAME hc.plugin_manifest COMMAND hc_plugin_tests)
set_tests_properties(hc.plugin_manifest PROPERTIES TIMEOUT 30)
hc_enable_qt_deployment(hc_plugin_tests TEST)
foreach(HC_FAULT IN ITEMS crash hang child detach slowstart attach threaddetach)
    qt_add_library(hc_plugin_fault_${HC_FAULT} SHARED pluginHostFaultFixture.cpp)
    target_include_directories(hc_plugin_fault_${HC_FAULT} PRIVATE ${PROJECT_SOURCE_DIR})
    target_compile_options(hc_plugin_fault_${HC_FAULT} PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
endforeach()
target_compile_definitions(hc_plugin_fault_crash PRIVATE HC_HOST_FAULT=1)
target_compile_definitions(hc_plugin_fault_hang PRIVATE HC_HOST_FAULT=2)
target_compile_definitions(hc_plugin_fault_child PRIVATE HC_HOST_FAULT=3)
target_compile_definitions(hc_plugin_fault_detach PRIVATE HC_HOST_FAULT=4)
target_compile_definitions(hc_plugin_fault_slowstart PRIVATE HC_HOST_FAULT=5)
target_compile_definitions(hc_plugin_fault_attach PRIVATE HC_HOST_FAULT=6)
target_compile_definitions(hc_plugin_fault_threaddetach PRIVATE HC_HOST_FAULT=7)
qt_add_executable(hc_plugin_process_tests tstPluginProcess.cpp)
qt_add_executable(hc_plugin_owner_fixture pluginOwnerFixture.cpp)
target_link_libraries(hc_plugin_owner_fixture PRIVATE hc_plugin_process)
target_compile_options(hc_plugin_owner_fixture PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_plugin_owner_fixture)
target_link_libraries(hc_plugin_process_tests PRIVATE hc_plugin_process Qt6::Test)
target_compile_options(hc_plugin_process_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_plugin_process_tests hc-plugin-host-x64 hc_plugin_owner_fixture hc_wcx_fixture hc_dopus_fixture hc_plugin_fault_crash hc_plugin_fault_hang hc_plugin_fault_child hc_plugin_fault_detach hc_plugin_fault_slowstart hc_plugin_fault_attach)
add_dependencies(hc_plugin_process_tests hc_plugin_fault_threaddetach)
add_test(NAME hc.plugin_process COMMAND hc_plugin_process_tests)
set_tests_properties(hc.plugin_process PROPERTIES TIMEOUT 45)
hc_enable_qt_deployment(hc_plugin_process_tests TEST)
qt_add_library(hc_wlx_fixture SHARED wlxFixture.cpp)
target_link_libraries(hc_wlx_fixture PRIVATE user32 gdi32)
target_compile_options(hc_wlx_fixture PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
set_target_properties(hc_wlx_fixture PROPERTIES SUFFIX ".wlx64")
qt_add_library(hc_wlx_sdk_fixture SHARED wlxSdkFixture.cpp wlxSdkFixture.def)
target_include_directories(hc_wlx_sdk_fixture PRIVATE ${PROJECT_SOURCE_DIR})
target_link_libraries(hc_wlx_sdk_fixture PRIVATE user32)
target_compile_options(hc_wlx_sdk_fixture PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
set_target_properties(hc_wlx_sdk_fixture PROPERTIES SUFFIX ".wlx64")
if(TARGET hc_smb_tests AND HC_ENABLE_LOCAL_TEST_TOOLS AND EXISTS "${PROJECT_SOURCE_DIR}/tools/Invoke-LocalUiTests.ps1")
    foreach(HC_SELECTION_DPR 1 1.5)
        string(REPLACE "." "_" HC_SELECTION_SUFFIX "${HC_SELECTION_DPR}")
        add_test(NAME hc.selection_ui_${HC_SELECTION_SUFFIX}
            COMMAND "${HC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
                -File "${PROJECT_SOURCE_DIR}/tools/Invoke-LocalUiTests.ps1"
                -Executable "$<TARGET_FILE:hc_smb_tests>" -SelectionOnly -Dpr ${HC_SELECTION_DPR} -TimeoutSeconds 90)
        set_tests_properties(hc.selection_ui_${HC_SELECTION_SUFFIX} PROPERTIES TIMEOUT 150 RUN_SERIAL TRUE LABELS "interactive;selection")
    endforeach()
    add_test(NAME hc.automation_ui
        COMMAND "${HC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
            -File "${PROJECT_SOURCE_DIR}/tools/Invoke-LocalUiTests.ps1"
            -Executable "$<TARGET_FILE:hc_smb_tests>" -AutomationOnly -Dpr 1)
    set_tests_properties(hc.automation_ui PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
    foreach(HC_WORKSPACE_DPR IN ITEMS 1 1.5)
        add_test(NAME hc.wlx_ui_${HC_WORKSPACE_DPR}
            COMMAND "${HC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
                -File "${PROJECT_SOURCE_DIR}/tools/Invoke-LocalUiTests.ps1"
                -Executable "$<TARGET_FILE:hc_smb_tests>" -WlxOnly -Dpr ${HC_WORKSPACE_DPR})
        set_tests_properties(hc.wlx_ui_${HC_WORKSPACE_DPR} PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE LABELS "interactive;wlx")
        add_test(NAME hc.workspace_ui_${HC_WORKSPACE_DPR}
            COMMAND "${HC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
                -File "${PROJECT_SOURCE_DIR}/tools/Invoke-LocalUiTests.ps1"
                -Executable "$<TARGET_FILE:hc_smb_tests>" -WorkspaceOnly -Dpr ${HC_WORKSPACE_DPR})
        set_tests_properties(hc.workspace_ui_${HC_WORKSPACE_DPR} PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)
        foreach(HC_BREADCRUMB_TEST IN ITEMS panelBreadcrumbUi panelBreadcrumbNavigationUi)
            add_test(NAME hc.breadcrumb_ui_${HC_BREADCRUMB_TEST}_${HC_WORKSPACE_DPR}
                COMMAND "${HC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
                    -File "${PROJECT_SOURCE_DIR}/tools/Invoke-LocalUiTests.ps1"
                    -Executable "$<TARGET_FILE:hc_smb_tests>" -TestFunctions ${HC_BREADCRUMB_TEST}
                    -Dpr ${HC_WORKSPACE_DPR} -TimeoutSeconds 90)
            set_tests_properties(hc.breadcrumb_ui_${HC_BREADCRUMB_TEST}_${HC_WORKSPACE_DPR}
                PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
        endforeach()
        add_test(NAME hc.qtitan_ui_${HC_WORKSPACE_DPR}
            COMMAND "${HC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
                -File "${PROJECT_SOURCE_DIR}/tools/Invoke-LocalUiTests.ps1"
                -Executable "$<TARGET_FILE:hc_smb_tests>" -QtitanOnly -Dpr ${HC_WORKSPACE_DPR} -TimeoutSeconds 240)
        set_tests_properties(hc.qtitan_ui_${HC_WORKSPACE_DPR} PROPERTIES TIMEOUT 270 RUN_SERIAL TRUE)
    endforeach()
endif()
if(TARGET hc_smb_tests)
    target_link_libraries(hc_smb_tests PRIVATE msi)
    add_dependencies(hc_smb_tests hc_plugin_fault_hang)
    add_dependencies(hc_smb_tests hc_wlx_fixture hc_wlx_sdk_fixture hc_tc_data_fixture hc_tc_panel_fixture hc_dopus_fixture)
endif()
qt_add_executable(hc_hosted_wlx_tests tstHostedWlx.cpp)
target_sources(hc_hosted_wlx_tests PRIVATE ../UniqueLibs/nativeMaterializer.cpp)
target_link_libraries(hc_hosted_wlx_tests PRIVATE hc_viewer_qt Qt6::Test Oleacc OleAut32 Ole32)
target_compile_options(hc_hosted_wlx_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_hosted_wlx_tests hc-plugin-host-x64 hc_wlx_fixture hc_wlx_sdk_fixture)
hc_enable_qt_deployment(hc_hosted_wlx_tests TEST PLUGINS)
if(HC_ENABLE_LOCAL_TEST_TOOLS AND EXISTS "${PROJECT_SOURCE_DIR}/tools/Test-ViewerSurface.ps1")
    foreach(HC_WLX_DPR IN ITEMS 1 1.5)
        add_test(NAME hc.hosted_wlx${HC_WLX_DPR} COMMAND "${HC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
            -File "${PROJECT_SOURCE_DIR}/tools/Test-ViewerSurface.ps1"
            -Executable "$<TARGET_FILE:hc_hosted_wlx_tests>" -Dpr ${HC_WLX_DPR})
        set_tests_properties(hc.hosted_wlx${HC_WLX_DPR} PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
    endforeach()
endif()
qt_add_executable(hc_wlx_selection_tests tstWlxSelection.cpp ../UniqueLibs/nativeMaterializer.cpp)
target_include_directories(hc_wlx_selection_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(hc_wlx_selection_tests PRIVATE hc_plugin_viewer_sessions Qt6::Widgets Qt6::Test)
target_compile_options(hc_wlx_selection_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_wlx_selection_tests hc-plugin-host-x64 hc_wlx_fixture hc_wlx_sdk_fixture)
hc_enable_qt_deployment(hc_wlx_selection_tests TEST PLUGINS)
if(HC_ENABLE_LOCAL_TEST_TOOLS AND EXISTS "${PROJECT_SOURCE_DIR}/tools/Test-ViewerSurface.ps1")
    foreach(HC_SELECTION_DPR IN ITEMS 1 1.5)
        add_test(NAME hc.wlx_selection${HC_SELECTION_DPR} COMMAND "${HC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
            -File "${PROJECT_SOURCE_DIR}/tools/Test-ViewerSurface.ps1"
            -Executable "$<TARGET_FILE:hc_wlx_selection_tests>" -Dpr ${HC_SELECTION_DPR})
        set_tests_properties(hc.wlx_selection${HC_SELECTION_DPR} PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
    endforeach()
endif()
qt_add_executable(hc_wcx_tests
    tstWcx.cpp
    ../UniqueLibs/wcxStorage.cpp
    ../UniqueLibs/wcxMutation.cpp
    ../UniqueLibs/nativeMaterializer.cpp
    ../UniqueLibs/storageProviders.cpp
    ../UniqueLibs/nativeWritableStorage.cpp
    ../commonLibs/operations/fileOperation.cpp
    ../commonLibs/operations/archiveOperation.cpp
    ../commonLibs/operations/moveOperation.cpp
    ../commonLibs/operations/jobScheduler.cpp
)
target_include_directories(hc_wcx_tests PRIVATE ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_compile_options(hc_wcx_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_wcx_tests PRIVATE Qt6::Test hc_wcx_backend)
add_dependencies(hc_wcx_tests hc_wcx_fixture)
add_test(NAME hc.wcx COMMAND hc_wcx_tests)
set_tests_properties(hc.wcx PROPERTIES TIMEOUT 45 ENVIRONMENT "HC_WCX_PLUGIN=")
add_custom_command(TARGET hc_wcx_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "$<TARGET_FILE:hc_wcx_fixture>" "$<TARGET_FILE_DIR:hc_wcx_tests>/hc_wcx_fixture.wcx64" VERBATIM)
get_target_property(HC_WCX_TEST_SOURCES hc_wcx_tests SOURCES)
list(REMOVE_ITEM HC_WCX_TEST_SOURCES tstWcx.cpp)
qt_add_executable(hc_plugin_helper_fixture pluginHelperFixture.cpp)
set_target_properties(hc_plugin_helper_fixture PROPERTIES AUTOMOC OFF AUTOUIC OFF HC_NATIVE_EXECUTABLE ON)
target_compile_options(hc_plugin_helper_fixture PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
qt_add_executable(hc_hosted_wcx_tests tstHostedWcx.cpp ${HC_WCX_TEST_SOURCES})
target_include_directories(hc_hosted_wcx_tests PRIVATE ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_link_libraries(hc_hosted_wcx_tests PRIVATE hc_plugin_process hc_wcx_backend Qt6::Test)
target_compile_options(hc_hosted_wcx_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_hosted_wcx_tests hc-plugin-host-x64 hc_wcx_fixture hc_plugin_helper_fixture hc_plugin_owner_fixture)
add_test(NAME hc.hosted_wcx COMMAND hc_hosted_wcx_tests)
set_tests_properties(hc.hosted_wcx PROPERTIES TIMEOUT 45)
hc_enable_qt_deployment(hc_hosted_wcx_tests TEST)
set(HC_SEVENZIP_CORPUS "${CMAKE_BINARY_DIR}/sevenzip-corpus/corpus.json" CACHE FILEPATH "Generated 7-Zip and libarchive verification corpus")
get_filename_component(HC_SEVENZIP_CORPUS_DIR "${HC_SEVENZIP_CORPUS}" DIRECTORY)
find_program(HC_CORPUS_POWERSHELL NAMES powershell REQUIRED)
add_custom_command(OUTPUT "${HC_SEVENZIP_CORPUS}"
    COMMAND "${HC_CORPUS_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass -File "${PROJECT_SOURCE_DIR}/tools/New-SevenZipCorpus.ps1"
        -OutputDirectory "${HC_SEVENZIP_CORPUS_DIR}" -ToolsDirectory "${CMAKE_BINARY_DIR}/sevenzip-tools"
    VERBATIM)
add_custom_target(hc_sevenzip_corpus DEPENDS "${HC_SEVENZIP_CORPUS}")
qt_add_executable(hc_sevenzip_tests tstSevenZip.cpp msiBrowseFixture.hpp ../UniqueLibs/archiveExtractJob.cpp ${HC_WCX_TEST_SOURCES})
target_include_directories(hc_sevenzip_tests PRIVATE ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_link_libraries(hc_sevenzip_tests PRIVATE hc_builtin_sevenzip hc_sevenzip_backend hc_wcx_backend Qt6::Test)
target_compile_options(hc_sevenzip_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_sevenzip_tests hc-plugin-host-x64 hc_sevenzip_corpus)
add_test(NAME hc.sevenzip COMMAND hc_sevenzip_tests -o "${CMAKE_BINARY_DIR}/sevenzip-$<CONFIG>.txt,txt")
set_tests_properties(hc.sevenzip PROPERTIES TIMEOUT 180 ENVIRONMENT "HC_SEVENZIP_CORPUS=${HC_SEVENZIP_CORPUS}")
hc_enable_qt_deployment(hc_sevenzip_tests TEST)
qt_add_executable(hc_comic_tests tstComic.cpp tstComic.hpp comicFixture.hpp ../UniqueLibs/comic/comicInfo.cpp ../UniqueLibs/comic/comicName.cpp ../UniqueLibs/comic/comicPages.cpp ../UniqueLibs/comic/comicStore.cpp ../UniqueLibs/comic/comicJob.cpp ${HC_WCX_TEST_SOURCES})
target_include_directories(hc_comic_tests PRIVATE ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_link_libraries(hc_comic_tests PRIVATE hc_builtin_sevenzip hc_sevenzip_backend hc_wcx_backend Qt6::Gui Qt6::Test)
target_compile_options(hc_comic_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_comic_tests hc-plugin-host-x64 hc_sevenzip_corpus)
add_test(NAME hc.comic COMMAND hc_comic_tests)
set_tests_properties(hc.comic PROPERTIES TIMEOUT 180 ENVIRONMENT "HC_SEVENZIP_CORPUS=${HC_SEVENZIP_CORPUS}")
hc_enable_qt_deployment(hc_comic_tests TEST PLUGINS)
set(HC_COMIC_FORM_SOURCES ../UniqueLibs/comic/comicInfo.cpp ../UniqueLibs/comic/comicName.cpp ../UniqueLibs/comic/comicStore.cpp ../UniqueLibs/comic/comicJob.cpp ../UniqueLibs/comic/comicFields.cpp
    ../UniqueLibs/comic/comicPages.cpp ../UniqueLibs/comic/comicProbe.cpp ../UniqueLibs/comic/comicSettings.cpp ../UniqueLibs/comic/comicSession.cpp ../UniqueLibs/comic/comicSession.hpp
    ../UniqueLibs/comic/comicForm.cpp ../UniqueLibs/comic/comicForm.hpp ../UniqueLibs/comic/comicPanes.cpp ../UniqueLibs/comic/comicPanes.hpp ../UniqueLibs/comic/comicTabs.cpp
    ../UniqueLibs/comic/comicTabs.hpp ../UniqueLibs/comic/comicCover.cpp ../UniqueLibs/comic/comicCover.hpp ../UniqueLibs/qtMessageDialog.hpp
    ../UniqueLibs/comic/comicFinder.cpp ../UniqueLibs/comic/comicFinder.hpp ../UniqueLibs/comic/comicFound.cpp ../UniqueLibs/comic/comicRidi.cpp ../UniqueLibs/comic/comicMatch.cpp ../UniqueLibs/comic/comicMatch.hpp)
qt_add_executable(hc_comic_ui_tests tstComicUi.cpp tstComicUi.hpp comicFixture.hpp comicHostFixture.hpp ../UniqueLibs/comic/comicSettingsPage.cpp ../UniqueLibs/comic/comicSettingsPage.hpp ${HC_COMIC_FORM_SOURCES} ${HC_WCX_TEST_SOURCES})
target_include_directories(hc_comic_ui_tests PRIVATE ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_link_libraries(hc_comic_ui_tests PRIVATE hc_builtin_sevenzip hc_sevenzip_backend hc_wcx_backend Fm::widgets Qt6::Widgets Qt6::Concurrent Qt6::Test)
target_compile_options(hc_comic_ui_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_comic_ui_tests hc-plugin-host-x64 hc_sevenzip_corpus)
add_test(NAME hc.comic_ui COMMAND hc_comic_ui_tests)
set_tests_properties(hc.comic_ui PROPERTIES TIMEOUT 180)
hc_enable_qt_deployment(hc_comic_ui_tests TEST PLUGINS)
qt_add_executable(hc_comic_online_tests tstComicOnline.cpp tstComicOnline.hpp ../UniqueLibs/comic/comicFound.cpp ../UniqueLibs/comic/comicRidi.cpp ../UniqueLibs/comic/comicName.cpp)
target_include_directories(hc_comic_online_tests PRIVATE ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_link_libraries(hc_comic_online_tests PRIVATE Qt6::Core Qt6::Test)
target_compile_options(hc_comic_online_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_test(NAME hc.comic_online COMMAND hc_comic_online_tests)
set_tests_properties(hc.comic_online PROPERTIES TIMEOUT 60)
hc_enable_qt_deployment(hc_comic_online_tests TEST)
qt_add_executable(hc_comic_find_tests tstComicFind.cpp tstComicFind.hpp comicFixture.hpp comicHostFixture.hpp comicLookupFixture.hpp ${HC_COMIC_FORM_SOURCES}
    ../UniqueLibs/comic/comicBrowser.cpp ../UniqueLibs/comic/comicBrowser.hpp ${HC_WCX_TEST_SOURCES})
target_include_directories(hc_comic_find_tests PRIVATE ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_link_libraries(hc_comic_find_tests PRIVATE hc_builtin_sevenzip hc_sevenzip_backend hc_wcx_backend Fm::widgets Qt6::Widgets Qt6::Concurrent Qt6::Test)
target_compile_options(hc_comic_find_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_comic_find_tests hc-plugin-host-x64 hc_sevenzip_corpus)
add_test(NAME hc.comic_find COMMAND hc_comic_find_tests)
set_tests_properties(hc.comic_find PROPERTIES TIMEOUT 180)
hc_enable_qt_deployment(hc_comic_find_tests TEST PLUGINS)
qt_add_executable(hc_comic_batch_tests tstComicBatch.cpp tstComicBatch.hpp comicFixture.hpp comicHostFixture.hpp comicLookupFixture.hpp ${HC_COMIC_FORM_SOURCES}
    ../UniqueLibs/comic/comicBatch.cpp ../UniqueLibs/comic/comicBatch.hpp ../UniqueLibs/comic/comicBatchView.cpp ../UniqueLibs/comic/comicBatchView.hpp ${HC_WCX_TEST_SOURCES})
target_include_directories(hc_comic_batch_tests PRIVATE ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_link_libraries(hc_comic_batch_tests PRIVATE hc_builtin_sevenzip hc_sevenzip_backend hc_wcx_backend Fm::widgets Qt6::Widgets Qt6::Concurrent Qt6::Test)
target_compile_options(hc_comic_batch_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_comic_batch_tests hc-plugin-host-x64 hc_sevenzip_corpus)
add_test(NAME hc.comic_batch COMMAND hc_comic_batch_tests)
set_tests_properties(hc.comic_batch PROPERTIES TIMEOUT 240)
hc_enable_qt_deployment(hc_comic_batch_tests TEST PLUGINS)
qt_add_executable(hc_archive_creation_tests tstArchiveCreation.cpp ${HC_WCX_TEST_SOURCES})
target_include_directories(hc_archive_creation_tests PRIVATE ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_link_libraries(hc_archive_creation_tests PRIVATE hc_archive_creation hc_wcx_backend Qt6::Test)
target_compile_options(hc_archive_creation_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_archive_creation_tests hc-plugin-host-x64 hc_dopus_fixture hc_sevenzip_corpus)
add_test(NAME hc.archive_creation COMMAND hc_archive_creation_tests)
set_tests_properties(hc.archive_creation PROPERTIES TIMEOUT 180)
hc_enable_qt_deployment(hc_archive_creation_tests TEST PLUGINS)
option(HC_ARCHIVE_STRESS_TESTS "Run archive acceptance tests exceeding 4 GiB and 65535 entries" OFF)
if(HC_ARCHIVE_STRESS_TESTS)
    add_test(NAME hc.archive_stress COMMAND hc_sevenzip_tests largeFile64Bit zip64EntryCount zip64OffsetMetadata
        -o "${CMAKE_BINARY_DIR}/archive-stress-$<CONFIG>.txt,txt")
    set_tests_properties(hc.archive_stress PROPERTIES TIMEOUT 1800 RUN_SERIAL TRUE LABELS "archive;large-data"
        ENVIRONMENT "HC_SEVENZIP_CORPUS=${HC_SEVENZIP_CORPUS};HC_ARCHIVE_STRESS=1")
endif()
if(NOT HC_UNEGG_USE STREQUAL "NONE")
    set(HC_UNEGG_CORPUS "${CMAKE_BINARY_DIR}/unegg-corpus/corpus.json" CACHE FILEPATH "ALZ/EGG verification corpus")
    get_filename_component(HC_UNEGG_CORPUS_DIR "${HC_UNEGG_CORPUS}" DIRECTORY)
    add_custom_command(OUTPUT "${HC_UNEGG_CORPUS}"
        COMMAND "${HC_CORPUS_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass -File "${PROJECT_SOURCE_DIR}/tools/New-UnEggCorpus.ps1"
            -OutputDirectory "${HC_UNEGG_CORPUS_DIR}"
        VERBATIM)
    add_custom_target(hc_unegg_corpus DEPENDS "${HC_UNEGG_CORPUS}")
    qt_add_executable(hc_unegg_tests tstUnEgg.cpp ${HC_WCX_TEST_SOURCES})
    target_include_directories(hc_unegg_tests PRIVATE ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}
        ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander "${CMAKE_BINARY_DIR}/_deps/UnEGG/include")
    target_link_libraries(hc_unegg_tests PRIVATE hc_builtin_unegg hc_unegg_backend hc_wcx_backend Qt6::Test)
    target_compile_definitions(hc_unegg_tests PRIVATE UNICODE _UNICODE)
    target_compile_options(hc_unegg_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
    add_dependencies(hc_unegg_tests hc-plugin-host-x64 hc_unegg_corpus)
    add_test(NAME hc.unegg COMMAND hc_unegg_tests -o "${CMAKE_BINARY_DIR}/unegg-$<CONFIG>.txt,txt")
    set_tests_properties(hc.unegg PROPERTIES TIMEOUT 180 ENVIRONMENT "HC_UNEGG_CORPUS=${HC_UNEGG_CORPUS}")
    hc_enable_qt_deployment(hc_unegg_tests TEST)
endif()
qt_add_executable(hc_materialization_tests
    tstMaterialization.cpp
    ../UniqueLibs/nativeMaterializer.cpp
    ../UniqueLibs/nativeMaterializer.hpp
    ../UniqueLibs/storageProviders.cpp
    ../commonLibs/storage/materializedContent.hpp
    ../commonLibs/operations/jobScheduler.cpp
)
target_include_directories(hc_materialization_tests PRIVATE
    ${PROJECT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/commonLibs
    ${PROJECT_SOURCE_DIR}/HyperCommander
)
target_compile_options(hc_materialization_tests PRIVATE
    $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>
)
target_link_libraries(hc_materialization_tests PRIVATE Qt6::Test)
add_test(NAME hc.materialization COMMAND hc_materialization_tests)
set_tests_properties(hc.materialization PROPERTIES TIMEOUT 45)
qt_add_executable(hc_file_lock_tests
    tstFileLocks.cpp
    ../UniqueLibs/nativeWritableStorage.cpp
    ../UniqueLibs/storageProviders.cpp
    ../commonLibs/operations/fileOperation.cpp
)
target_include_directories(hc_file_lock_tests PRIVATE
    ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_link_libraries(hc_file_lock_tests PRIVATE hc_file_locks hc_viewer_core Qt6::Test advapi32 shell32 ole32)
target_compile_options(hc_file_lock_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_test(NAME hc.file_locks COMMAND hc_file_lock_tests)
set_tests_properties(hc.file_locks PROPERTIES TIMEOUT 180)
hc_enable_qt_deployment(hc_file_lock_tests TEST)

# Process/service collection, actions and the admin system-session protocol.
qt_add_executable(hc_system_tests tstSystemCore.cpp)
target_include_directories(hc_system_tests PRIVATE
    ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_link_libraries(hc_system_tests PRIVATE hc_file_locks hc_system Qt6::Test advapi32 shell32 ole32)
target_compile_options(hc_system_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_test(NAME hc.system COMMAND hc_system_tests)
set_tests_properties(hc.system PROPERTIES TIMEOUT 120)
hc_enable_qt_deployment(hc_system_tests TEST)

qt_add_executable(hc_write_tests
    tstWrites.cpp
    ../UniqueLibs/nativeFileElevation.cpp
    ../UniqueLibs/nativeWritableStorage.cpp
    ../UniqueLibs/nativeWritableStorage.hpp
    ../UniqueLibs/storageProviders.cpp
    ../commonLibs/storage/writableStorage.hpp
    ../commonLibs/operations/fileOperation.cpp
    ../commonLibs/operations/fileOperation.hpp
    ../commonLibs/operations/jobScheduler.cpp
)
target_include_directories(hc_write_tests PRIVATE
    ${PROJECT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/commonLibs
    ${PROJECT_SOURCE_DIR}/HyperCommander
)
target_compile_options(hc_write_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_write_tests PRIVATE Qt6::Test Advapi32 Shell32 Ole32)
add_test(NAME hc.writes COMMAND hc_write_tests)
set_tests_properties(hc.writes PROPERTIES TIMEOUT 90 ENVIRONMENT "HC_MUTATION_ROOT=")
qt_add_executable(hc_attribute_tests tstFileAttributes.cpp
    ../UniqueLibs/nativeFileElevation.cpp ../UniqueLibs/nativeWritableStorage.cpp
    ../UniqueLibs/storageProviders.cpp ../commonLibs/operations/fileOperation.cpp
    ../commonLibs/operations/jobScheduler.cpp)
target_include_directories(hc_attribute_tests PRIVATE ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_compile_options(hc_attribute_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_attribute_tests PRIVATE Qt6::Test Advapi32 Shell32 Ole32)
add_test(NAME hc.attributes COMMAND hc_attribute_tests)
set_tests_properties(hc.attributes PROPERTIES TIMEOUT 90)
hc_enable_qt_deployment(hc_attribute_tests TEST)
qt_add_executable(hc_attribute_ui_tests tstFileAttributesUi.cpp
    ../HyperCommander/UIs/fileAttributesDialog.cpp ../HyperCommander/UIs/dialogShell.cpp ../HyperCommander/UIs/nativePathCompletion.cpp
    ../UniqueLibs/nativeFileElevation.cpp ../UniqueLibs/nativeWritableStorage.cpp
    ../UniqueLibs/storageProviders.cpp ../commonLibs/operations/fileOperation.cpp
    ../commonLibs/operations/jobScheduler.cpp)
target_include_directories(hc_attribute_ui_tests PRIVATE ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_compile_options(hc_attribute_ui_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_attribute_ui_tests PRIVATE Qt6::Test Qt6::Concurrent Fm::widgets Advapi32 Shell32 Ole32)
add_test(NAME hc.attributes_ui COMMAND hc_attribute_ui_tests)
set_tests_properties(hc.attributes_ui PROPERTIES TIMEOUT 45)
hc_enable_qt_deployment(hc_attribute_ui_tests TEST PLUGINS)
qt_add_executable(hc_job_tests tstJobs.cpp ../commonLibs/operations/jobScheduler.cpp ../commonLibs/operations/jobScheduler.hpp)
target_include_directories(hc_job_tests PRIVATE ${PROJECT_SOURCE_DIR})
target_compile_options(hc_job_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_job_tests PRIVATE Qt6::Test)
add_test(NAME hc.jobs COMMAND hc_job_tests)
set_tests_properties(hc.jobs PROPERTIES TIMEOUT 30)
if(HC_ENABLE_LOCAL_TEST_TOOLS AND EXISTS "${PROJECT_SOURCE_DIR}/tools/Test-QtitanCompatibility.ps1")
    add_test(NAME hc.qtitan COMMAND "${HC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass -File "${PROJECT_SOURCE_DIR}/tools/Test-QtitanCompatibility.ps1"
        -GeneratedRoot "${CMAKE_BINARY_DIR}/watercolor/third_party/QtitanDataGrid/src")
    set_tests_properties(hc.qtitan PROPERTIES TIMEOUT 30)
endif()

qt_add_executable(hc_column_tests tstColumnWidths.cpp
    ../commonLibs/columns/columnContracts.hpp
    ../commonLibs/columns/builtInColumns.hpp
    ../commonLibs/columns/columnProfileStorage.hpp
    ../commonLibs/columns/pathRowIndex.hpp
    ../commonLibs/view/columnWidthCodec.hpp ../commonLibs/view/columnWidthPolicy.hpp ../commonLibs/view/listIconSize.hpp ../UniqueLibs/columnWidthSettings.hpp)
target_include_directories(hc_column_tests PRIVATE ${PROJECT_SOURCE_DIR})
target_compile_options(hc_column_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_column_tests PRIVATE hc_script_runtime Qt6::Test Qt6::Concurrent Qt6::Widgets Qtitan::Grid)
add_test(NAME hc.columns COMMAND hc_column_tests)
set_tests_properties(hc.columns PROPERTIES TIMEOUT 30)

qt_add_executable(hc_sort_rank_tests tstSortRankWorker.cpp ../commonLibs/columns/sortRankWorker.hpp ../commonLibs/columns/columnSort.hpp)
target_include_directories(hc_sort_rank_tests PRIVATE ${PROJECT_SOURCE_DIR})
target_compile_options(hc_sort_rank_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_sort_rank_tests PRIVATE Qt6::Test Qt6::Core Qt6::Gui)
add_test(NAME hc.sortRanks COMMAND hc_sort_rank_tests)
set_tests_properties(hc.sortRanks PROPERTIES TIMEOUT 120)

qt_add_executable(hc_flat_listing_tests tstFlatListing.cpp ../UniqueLibs/flatListingSession.hpp ../UniqueLibs/inputGate.cpp ../UniqueLibs/storageProviders.cpp ../UniqueLibs/storageProviders.hpp)
target_include_directories(hc_flat_listing_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/UniqueLibs ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_compile_options(hc_flat_listing_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_flat_listing_tests PRIVATE Qt6::Test Qt6::Concurrent Qt6::Widgets)
add_test(NAME hc.flatListing COMMAND hc_flat_listing_tests)
set_tests_properties(hc.flatListing PROPERTIES TIMEOUT 60)

qt_add_executable(hc_command_tests tstCommands.cpp ../commonLibs/commands/commandBus.hpp)
target_include_directories(hc_command_tests PRIVATE ${PROJECT_SOURCE_DIR})
target_compile_options(hc_command_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_command_tests PRIVATE Qt6::Test)
add_test(NAME hc.commands COMMAND hc_command_tests)
set_tests_properties(hc.commands PROPERTIES
    TIMEOUT 30
)

qt_add_executable(hc_storage_tests tstStorage.cpp memoryStorage.hpp
    ../UniqueLibs/storageProviders.cpp
    ../UniqueLibs/storageProviders.hpp
    ../commonLibs/storage/storage.hpp)
target_include_directories(hc_storage_tests PRIVATE ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_compile_options(hc_storage_tests PRIVATE
    $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>
)
target_link_libraries(hc_storage_tests PRIVATE Qt6::Test)
add_test(NAME hc.storage COMMAND hc_storage_tests)
set_tests_properties(hc.storage PROPERTIES
    TIMEOUT 30
)

qt_add_executable(hc_path_tests
    tstPath.cpp
    stdafx.h
    ../commonLibs/cmnPath.cpp
)
target_include_directories(hc_path_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/HyperCommander
    ${PROJECT_SOURCE_DIR}/commonLibs
)
target_compile_definitions(hc_path_tests PRIVATE UNICODE _UNICODE)
target_compile_options(hc_path_tests PRIVATE
    $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>
)
target_link_libraries(hc_path_tests PRIVATE Qt6::Test advapi32)
add_test(NAME hc.path COMMAND hc_path_tests)
set_tests_properties(hc.path PROPERTIES
    TIMEOUT 30
)

if(HC_ENABLE_LOCAL_TEST_TOOLS AND EXISTS "${PROJECT_SOURCE_DIR}/tools/Test-SourceInventory.ps1")
    add_test(NAME hc.sources
        COMMAND "${HC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
            -File "${PROJECT_SOURCE_DIR}/tools/Test-SourceInventory.ps1"
            -SourceRoot "${PROJECT_SOURCE_DIR}"
            -SourceList "${CMAKE_BINARY_DIR}/hc-product-sources.txt"
    )
    set_tests_properties(hc.sources PROPERTIES TIMEOUT 30)
endif()
if(HC_ENABLE_LOCAL_TEST_TOOLS AND EXISTS "${PROJECT_SOURCE_DIR}/tools/Test-AppStartup.ps1")
    add_test(NAME hc.startup
        COMMAND "${HC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
            -File "${PROJECT_SOURCE_DIR}/tools/Test-AppStartup.ps1"
            -Executable "$<TARGET_FILE:HyperCommander>"
            -QtBin "$<TARGET_FILE_DIR:Qt6::Core>"
            -OutputRoot "${CMAKE_BINARY_DIR}/startup/$<CONFIG>"
    )
    set_tests_properties(hc.startup PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE)
endif()

if(TARGET hc_smb_tests AND HC_ENABLE_LOCAL_TEST_TOOLS AND EXISTS "${PROJECT_SOURCE_DIR}/tools/Invoke-LocalUiTests.ps1")
    foreach(HC_ISO_DPR IN ITEMS 1 1.5)
        add_test(NAME hc.iso_ui_${HC_ISO_DPR}
            COMMAND "${HC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
                -File "${PROJECT_SOURCE_DIR}/tools/Invoke-LocalUiTests.ps1"
                -Executable "$<TARGET_FILE:hc_smb_tests>" -IsoOnly -Dpr ${HC_ISO_DPR})
        set_tests_properties(hc.iso_ui_${HC_ISO_DPR} PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)
    endforeach()
    add_test(NAME hc.settings_ui
        COMMAND "${HC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
            -File "${PROJECT_SOURCE_DIR}/tools/Invoke-LocalUiTests.ps1"
            -Executable "$<TARGET_FILE:hc_smb_tests>" -SettingsOnly -Dpr 1 -TimeoutSeconds 60)
    set_tests_properties(hc.settings_ui PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)
    add_test(NAME hc.archive_ui
        COMMAND "${HC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
            -File "${PROJECT_SOURCE_DIR}/tools/Invoke-LocalUiTests.ps1"
            -Executable "$<TARGET_FILE:hc_smb_tests>" -ArchiveOnly -Dpr 1 -TimeoutSeconds 120)
    set_tests_properties(hc.archive_ui PROPERTIES TIMEOUT 150 RUN_SERIAL TRUE ENVIRONMENT "HC_SEVENZIP_CORPUS=${HC_SEVENZIP_CORPUS};HC_UNEGG_CORPUS=${HC_UNEGG_CORPUS}")
    add_test(NAME hc.data_plugin_ui
        COMMAND "${HC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
            -File "${PROJECT_SOURCE_DIR}/tools/Invoke-LocalUiTests.ps1"
            -Executable "$<TARGET_FILE:hc_smb_tests>" -DataOnly -Dpr 1)
    set_tests_properties(hc.data_plugin_ui PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)
    add_test(NAME hc.network_startup
        COMMAND "${HC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
            -File "${PROJECT_SOURCE_DIR}/tools/Invoke-LocalUiTests.ps1"
            -Executable "$<TARGET_FILE:hc_smb_tests>" -NetworkStartupOnly -Dpr 1)
    set_tests_properties(hc.network_startup PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE)
endif()

if(HC_ENABLE_LOCAL_TEST_TOOLS AND EXISTS "${PROJECT_SOURCE_DIR}/tools/Test-DeployedRuntime.ps1")
    add_test(NAME hc.deployment
        COMMAND "${HC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
            -File "${PROJECT_SOURCE_DIR}/tools/Test-DeployedRuntime.ps1"
            -Executable "$<TARGET_FILE:HyperCommander>"
            -TestExecutables "$<TARGET_FILE:hc_settings_tests>|$<TARGET_FILE:hc_automation_tests>|$<TARGET_FILE:hc_search_tests>|$<TARGET_FILE:hc_workspace_tests>|$<TARGET_FILE:hc_path_tests>|$<TARGET_FILE:hc_storage_tests>|$<TARGET_FILE:hc_command_tests>|$<TARGET_FILE:hc_column_tests>|$<TARGET_FILE:hc_job_tests>|$<TARGET_FILE:hc_write_tests>|$<TARGET_FILE:hc_materialization_tests>|$<TARGET_FILE:hc_wcx_tests>|$<TARGET_FILE:hc_hosted_wcx_tests>|$<TARGET_FILE:hc_viewer_tests>|$<TARGET_FILE:hc_viewer_surface_tests>|$<TARGET_FILE:hc_plugin_tests>|$<TARGET_FILE:hc_plugin_process_tests>|$<TARGET_FILE:hc_hosted_wlx_tests>|$<TARGET_FILE:hc_wlx_detection_tests>|$<TARGET_FILE:hc_wlx_selection_tests>|$<TARGET_FILE:hc_hosted_data_tests>|$<TARGET_FILE:hc_hosted_dopus_tests>|$<TARGET_FILE:hc_dopus_viewer_tests>|$<TARGET_FILE:hc_iso_engine_tests>|$<TARGET_FILE:hc_iso_provider_tests>|$<TARGET_FILE:hc_iso_wcx_tests>|$<TARGET_FILE:hc_iso_job_tests>"
            -OutputRoot "${CMAKE_BINARY_DIR}/deployment/$<CONFIG>"
    )
    # This runs the product and every deployed test executable sequentially. The
    # nested archive suites bring the measured Debug total to 87 seconds; keep
    # process-level limits while allowing deployment/copy and startup overhead.
    set_tests_properties(hc.deployment PROPERTIES TIMEOUT 360 RUN_SERIAL TRUE)
endif()

# CTest comes from this configure's CMake installation, never an unrelated PATH entry.
option(HC_LIVE_SMB_ARCHIVE_TESTS "Validate nested archives on HC_SMB_SERVER/HC_SMB_SHARE" OFF)
if(HC_LIVE_SMB_ARCHIVE_TESTS)
    if(NOT TARGET hc_smb_tests OR HC_UNEGG_USE STREQUAL "NONE")
        message(FATAL_ERROR "Live archive matrix requires HC_BUILD_SMB_TESTS and an approved HC_UNEGG_USE")
    endif()
    add_test(NAME hc.archive_nested_smb COMMAND hc_smb_tests builtinNestedArchives passwordAndNestedArchivesUi
        missingDirectoryAndRecovery cancelledAndLateNavigation -o "${CMAKE_BINARY_DIR}/archive-smb-$<CONFIG>.txt,txt")
    set_tests_properties(hc.archive_nested_smb PROPERTIES TIMEOUT 240 RUN_SERIAL TRUE LABELS "archive;smb;live"
        ENVIRONMENT "HC_UI_LOCAL_ROOT=;HC_SEVENZIP_CORPUS=${HC_SEVENZIP_CORPUS};HC_UNEGG_CORPUS=${HC_UNEGG_CORPUS}")
endif()

add_custom_target(hc_check
    COMMAND "${CMAKE_CTEST_COMMAND}" -C "$<CONFIG>" --output-on-failure --no-tests=error --parallel 4
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
    DEPENDS hc_dopus_viewer_tests hc_hosted_dopus_tests hc_hosted_data_tests hc_wlx_selection_tests hc_wlx_detection_tests hc_path_tests hc_storage_tests hc_command_tests hc_column_tests hc_job_tests hc_write_tests hc_materialization_tests hc_wcx_tests hc_hosted_wcx_tests hc_hosted_wlx_tests hc_viewer_tests hc_viewer_surface_tests hc_plugin_tests hc_plugin_process_tests HyperCommander
    USES_TERMINAL
    VERBATIM
)
add_dependencies(hc_check hc_iso_engine_tests hc_iso_provider_tests hc_iso_wcx_tests hc_iso_job_tests)
add_dependencies(hc_check hc_archive_creation_tests hc_plugin_management_tests)
add_dependencies(hc_check hc_operation_recovery_tests)
add_dependencies(hc_check hc_file_lock_tests)
add_dependencies(hc_check hc_system_tests)
qt_add_executable(hc_file_lock_ui_tests tstFileLockUi.cpp
    ../HyperCommander/UIs/fileLockDialog.cpp
    ../HyperCommander/UIs/dialogShell.cpp
    ../HyperCommander/UIs/nativePathCompletion.cpp
)
target_include_directories(hc_file_lock_ui_tests PRIVATE
    ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_link_libraries(hc_file_lock_ui_tests PRIVATE hc_file_locks hc_viewer_qt Qt6::Test Qt6::Concurrent Fm::widgets advapi32 shell32)
target_compile_options(hc_file_lock_ui_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_test(NAME hc.file_lock_ui COMMAND hc_file_lock_ui_tests)
set_tests_properties(hc.file_lock_ui PROPERTIES TIMEOUT 120)
hc_enable_qt_deployment(hc_file_lock_ui_tests TEST PLUGINS)
add_dependencies(hc_check hc_file_lock_ui_tests)
add_dependencies(hc_check hc_workspace_tests hc_search_tests hc_automation_tests hc_script_api_tests)
add_dependencies(hc_check hc_background_tests hc_lua_tests hc_sevenzip_tests hc_script_editor_tests hc_rule_tests)
if(TARGET hc_unegg_tests)
    add_dependencies(hc_check hc_unegg_tests)
endif()
if(TARGET hc_dopus_sdk_abi_tests)
    add_dependencies(hc_check hc_dopus_sdk_abi_tests)
endif()

if(TARGET hc_smb_tests AND HC_ENABLE_LOCAL_TEST_TOOLS AND EXISTS "${PROJECT_SOURCE_DIR}/tools/Invoke-LocalUiTests.ps1")
    add_dependencies(hc_check hc_smb_tests)
endif()

foreach(HC_TEST_TARGET IN ITEMS hc_path_tests hc_storage_tests hc_command_tests hc_column_tests hc_job_tests hc_write_tests hc_materialization_tests hc_wcx_tests)
    if(HC_TEST_TARGET STREQUAL "hc_column_tests")
        hc_enable_qt_deployment(${HC_TEST_TARGET} TEST PLUGINS)
    else()
        hc_enable_qt_deployment(${HC_TEST_TARGET} TEST)
    endif()
endforeach()


qt_add_executable(hc_file_icon_tests
    tstFileIcons.cpp
    ../UniqueLibs/fileIconService.cpp
    ../UniqueLibs/nativeIconExtractor.cpp
)
target_include_directories(hc_file_icon_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_compile_definitions(hc_file_icon_tests PRIVATE UNICODE _UNICODE)
target_compile_options(hc_file_icon_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_file_icon_tests PRIVATE Qt6::Widgets Qt6::Concurrent Qt6::Test shell32 ole32)
add_test(NAME hc.file_icons COMMAND hc_file_icon_tests)
set_tests_properties(hc.file_icons PROPERTIES TIMEOUT 60)
hc_enable_qt_deployment(hc_file_icon_tests TEST PLUGINS)
add_dependencies(hc_check hc_file_icon_tests)

# Hangul/English caret, badge and composition of the input fields, driven by the text editor's caret settings.
qt_add_executable(hc_input_indicator_tests tstInputIndicator.cpp)
target_include_directories(hc_input_indicator_tests PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/HyperCommander" "${PROJECT_SOURCE_DIR}/commonLibs" "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(hc_input_indicator_tests PRIVATE Fm::widgets Qt6::Test imm32)
target_compile_options(hc_input_indicator_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_test(NAME hc.input_indicator COMMAND hc_input_indicator_tests)
set_tests_properties(hc.input_indicator PROPERTIES TIMEOUT 60)
hc_enable_qt_deployment(hc_input_indicator_tests TEST PLUGINS)
add_dependencies(hc_check hc_input_indicator_tests)

qt_add_executable(hc_settings_tests tstSettings.cpp)
target_include_directories(hc_settings_tests PRIVATE "${PROJECT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs" "${PROJECT_SOURCE_DIR}/HyperCommander")
target_link_libraries(hc_settings_tests PRIVATE Qt6::Test)
target_compile_definitions(hc_settings_tests PRIVATE HC_PRODUCT_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_compile_options(hc_settings_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_test(NAME hc.settings COMMAND hc_settings_tests)
set_tests_properties(hc.settings PROPERTIES TIMEOUT 30)
hc_enable_qt_deployment(hc_settings_tests TEST)
add_dependencies(hc_check hc_settings_tests hc_tag_settings_tests)

# Product-owned shell: no Fm::dialogs or Fm::settings dependency.
qt_add_executable(hc_command_ui_tests tstCommandUi.cpp
    ../UniqueLibs/commandUiConfig.hpp ../UniqueLibs/commandUiWidgets.hpp ../UniqueLibs/userMenu.hpp
    ../HyperCommander/HyperCommander.qrc)
target_include_directories(hc_command_ui_tests PRIVATE "${PROJECT_SOURCE_DIR}")
target_link_libraries(hc_command_ui_tests PRIVATE Qt6::Test Fm::widgets)
target_compile_options(hc_command_ui_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_test(NAME hc.command_ui COMMAND hc_command_ui_tests)
set_tests_properties(hc.command_ui PROPERTIES TIMEOUT 30)
hc_enable_qt_deployment(hc_command_ui_tests TEST PLUGINS)
add_dependencies(hc_check hc_command_ui_tests)

qt_add_executable(hc_dialog_foundation_tests
    ../UniqueLibs/nativeFileElevation.cpp ../UniqueLibs/nativeWritableStorage.cpp
    ../UniqueLibs/storageProviders.cpp ../commonLibs/operations/fileOperation.cpp
    ../HyperCommander/UIs/renameHistoryDialog.cpp
    ../HyperCommander/UIs/linkCreationDialog.cpp
    ../UniqueLibs/linkCreation.cpp
    tstDialogFoundation.cpp
    ../HyperCommander/UIs/fileToolsDialogs.cpp
    ../HyperCommander/UIs/batchRenameDialog.cpp
    ../HyperCommander/UIs/fileToolsDialogs.hpp
    ../HyperCommander/UIs/dialogShell.cpp
    ../HyperCommander/UIs/dialogShell.hpp
    ../HyperCommander/UIs/nativePathCompletion.cpp
    ../HyperCommander/UIs/settingsDraft.hpp
)
target_include_directories(hc_dialog_foundation_tests PRIVATE "${PROJECT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs" "${PROJECT_SOURCE_DIR}/HyperCommander")
target_sources(hc_dialog_foundation_tests PRIVATE
    ../UniqueLibs/columnPluginFields.cpp ../UniqueLibs/columnNativeFields.cpp ../commonLibs/cmnPath.cpp
    ../UniqueLibs/qtPluginHostSettings.cpp ../UniqueLibs/nativeMaterializer.cpp
    ../UniqueLibs/meta/companionDialog.cpp ../UniqueLibs/meta/companionPlanner.cpp ../UniqueLibs/meta/companionJob.cpp)
target_compile_definitions(hc_dialog_foundation_tests PRIVATE UNICODE _UNICODE)
target_link_libraries(hc_dialog_foundation_tests PRIVATE hc_tag_fields hc_plugin_viewer_qt hc_archive_creation Qt6::CorePrivate hc_viewer_qt Qt6::Test Qt6::Concurrent Fm::widgets Advapi32 Shell32)
target_compile_options(hc_dialog_foundation_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_test(NAME hc.dialog_foundation COMMAND hc_dialog_foundation_tests)
set_tests_properties(hc.dialog_foundation PROPERTIES TIMEOUT 60)
hc_enable_qt_deployment(hc_dialog_foundation_tests TEST PLUGINS)
add_dependencies(hc_check hc_dialog_foundation_tests)

qt_add_executable(hc_file_rule_tests tstFileColorRules.cpp)
target_include_directories(hc_file_rule_tests PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs" "${PROJECT_SOURCE_DIR}/HyperCommander")
target_link_libraries(hc_file_rule_tests PRIVATE Qt6::Test Qt6::Widgets Fm::style)
target_compile_options(hc_file_rule_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_test(NAME hc.file_rules COMMAND hc_file_rule_tests)
set_tests_properties(hc.file_rules PROPERTIES TIMEOUT 60)
hc_enable_qt_deployment(hc_file_rule_tests TEST PLUGINS)
add_dependencies(hc_check hc_file_rule_tests)

qt_add_executable(hc_audio_tests tstAudio.cpp
    ../UniqueLibs/audio/audioEngine.cpp ../UniqueLibs/audio/audioSession.cpp ../UniqueLibs/nativeMaterializer.cpp
    ../commonLibs/operations/jobScheduler.cpp
    ../UniqueLibs/audio/loudnessMeter.cpp ../UniqueLibs/audio/loudnessStore.cpp)
target_include_directories(hc_audio_tests PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/UniqueLibs/media"
    "${PROJECT_SOURCE_DIR}/commonLibs" "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin")
target_link_libraries(hc_audio_tests PRIVATE Qt6::Test Qt6::Core Qt6::Sql Qt6::Multimedia Qt6::Concurrent hc_sqlite_runtime hc_media_converter hc_media_ffmpeg hc_ebur128)
target_compile_options(hc_audio_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_test(NAME hc.audio COMMAND hc_audio_tests)
set_tests_properties(hc.audio PROPERTIES TIMEOUT 120)
hc_enable_qt_deployment(hc_audio_tests TEST PLUGINS)
add_dependencies(hc_check hc_audio_tests hc_media_tests)

option(HC_FULL_DPR_TESTS "Repeat the complete document suites at every DPR" OFF)
set(HC_DOCUMENT_DPR_FUNCTIONS_0 "all")
if(NOT HC_FULL_DPR_TESTS)
    set(HC_DOCUMENT_DPR_FUNCTIONS_0 "nativeSdkContainerAndTwoHelperTabs")
endif()
set(HC_DOCUMENT_DPR_FUNCTIONS_1 "all")
if(NOT HC_FULL_DPR_TESTS)
    set(HC_DOCUMENT_DPR_FUNCTIONS_1 "chromePaneThemeAndTablessShell,visibleInputAndStableMenus,helperNativeKeyboardRoute")
endif()
set(HC_DOCUMENT_DPR_FUNCTIONS_2 "all")
if(NOT HC_FULL_DPR_TESTS)
    set(HC_DOCUMENT_DPR_FUNCTIONS_2 "continuousPdfBeyondWidgetLimitReachesLastPage,continuousPdfShowsLastPageWithoutWholeBookBitmap,pdfThumbnailsFitAndCenter,pdfPixelsMatchReference,pdfLayoutsMatchReference,pdfRevisitedPagesAreNotRendered,pdfEditsReplaceRenderedPages,imageFitTracksViewportAfterHiddenLoad")
endif()
set(HC_DOCUMENT_DPR_FUNCTIONS_3 "all")
if(NOT HC_FULL_DPR_TESTS)
    set(HC_DOCUMENT_DPR_FUNCTIONS_3 "statusBarMeasuredLayout,statusBarWorkspace,statusBarPdfAndImage,pdfTabNavigationFocus,isolatedComicArchiveReading,isolatedImageSiblingKeyboardNavigation,twoF3WindowsSwitchKeyboardInput")
endif()

qt_add_executable(hc_document_video_tests document/tstDocumentVideo.cpp)
target_link_libraries(hc_document_video_tests PRIVATE hc_document_widgets hc_video_ui hc_video_service Qt6::Test Qt6::Concurrent)
target_include_directories(hc_document_video_tests PRIVATE "${PROJECT_SOURCE_DIR}/HyperEditor")
target_compile_options(hc_document_video_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_document_video_tests hc-plugin-host-x64)
hc_enable_qt_deployment(hc_document_video_tests TEST PLUGINS)
hc_deploy_document_engine(hc_document_video_tests)
add_test(NAME hc.document.video COMMAND hc_document_video_tests)
set_tests_properties(hc.document.video PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;HC_VIDEO_PATTERN_TEST=1")
add_dependencies(hc_check hc_document_video_tests)

qt_add_executable(hc_document_p0_tests document/tstDocumentP0.cpp)
if(HC_RHWP_PRODUCT_RUNTIME_DIRECTORY AND HC_RHWP_APPROVED_INVENTORY_SHA256)
    target_compile_definitions(hc_document_p0_tests PRIVATE HC_TEST_RHWP_HOST_RUNTIME=1)
endif()
target_link_libraries(hc_document_p0_tests PRIVATE hc_document_widgets hc_plugin_process Qt6::Test Qt6::Concurrent)
target_compile_options(hc_document_p0_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_document_p0_tests hc_hyperviewer_package hc-plugin-host-x64)
hc_enable_qt_deployment(hc_document_p0_tests TEST PLUGINS)
add_test(NAME hc.document.p0 COMMAND hc_document_p0_tests -o "${CMAKE_BINARY_DIR}/document-p0-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.p0 PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)

foreach(HC_DOCUMENT_DPR IN ITEMS 1 1.5 2)
    add_test(NAME hc.document.p0_dpr${HC_DOCUMENT_DPR} COMMAND "${HC_POWERSHELL}"
        -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/document/Run-DocumentP0.ps1"
        -Executable "$<TARGET_FILE:hc_document_p0_tests>" -Dpr "${HC_DOCUMENT_DPR}"
        -Log "${CMAKE_BINARY_DIR}/document-p0-dpr${HC_DOCUMENT_DPR}-$<CONFIG>.txt" -TestFunctions "${HC_DOCUMENT_DPR_FUNCTIONS_0}")
    set_tests_properties(hc.document.p0_dpr${HC_DOCUMENT_DPR} PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
endforeach()
add_dependencies(hc_check hc_document_p0_tests)

qt_add_executable(hc_document_p1_tests document/tstDocumentP1.cpp)
target_link_libraries(hc_document_p1_tests PRIVATE hc_document_widgets Qt6::Test Qt6::Concurrent)
target_compile_options(hc_document_p1_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_document_p1_tests hc_hyperviewer_package)
hc_enable_qt_deployment(hc_document_p1_tests TEST PLUGINS)
add_test(NAME hc.document.p1 COMMAND hc_document_p1_tests -o "${CMAKE_BINARY_DIR}/document-p1-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.p1 PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
add_dependencies(hc_check hc_document_p1_tests)

foreach(HC_DOCUMENT_DPR IN ITEMS 1 1.5 2)
    add_test(NAME hc.document.p1_dpr${HC_DOCUMENT_DPR} COMMAND "${HC_POWERSHELL}"
        -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/document/Run-DocumentP0.ps1"
        -Executable "$<TARGET_FILE:hc_document_p1_tests>" -Dpr "${HC_DOCUMENT_DPR}"
        -Log "${CMAKE_BINARY_DIR}/document-p1-dpr${HC_DOCUMENT_DPR}-$<CONFIG>.txt" -TestFunctions "${HC_DOCUMENT_DPR_FUNCTIONS_1}")
    set_tests_properties(hc.document.p1_dpr${HC_DOCUMENT_DPR} PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
endforeach()

hc_deploy_document_engine(hc_document_p0_tests)
hc_deploy_document_engine(hc_document_p1_tests)

# Recovery copies in <config>/recovery: retention, migration, abnormal-exit prompt, archive write-back, settings page.
qt_add_executable(hc_document_recovery_tests document/tstDocumentRecovery.cpp)
target_link_libraries(hc_document_recovery_tests PRIVATE hc_document_widgets hc_epub_package Qt6::Test Qt6::Concurrent)
target_compile_options(hc_document_recovery_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_document_recovery_tests hc_hyperviewer_package)
hc_enable_qt_deployment(hc_document_recovery_tests TEST PLUGINS)
add_test(NAME hc.document.recovery COMMAND hc_document_recovery_tests -o "${CMAKE_BINARY_DIR}/document-recovery-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.recovery PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
add_dependencies(hc_check hc_document_recovery_tests)
hc_deploy_document_engine(hc_document_recovery_tests)

qt_add_executable(hc_new_document_tests document/tstNewDocument.cpp)
target_link_libraries(hc_new_document_tests PRIVATE hc_document_widgets hc_epub_package Qt6::Test Qt6::Concurrent)
target_compile_options(hc_new_document_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_new_document_tests hc_hyperviewer_package)
hc_enable_qt_deployment(hc_new_document_tests TEST PLUGINS)
hc_deploy_document_engine(hc_new_document_tests)
add_test(NAME hc.document.new COMMAND hc_new_document_tests -o "${CMAKE_BINARY_DIR}/document-new-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.new PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
add_dependencies(hc_check hc_new_document_tests)

# 탐색기 · 워크스페이스 모드의 화면 없는 핵심(모델 · 필터 · 바깥 묶음 · 상태 파일 · MRE 가져오기 · 상위 찾기).
qt_add_executable(hc_explorer_core_tests document/tstExplorerCore.cpp)
target_link_libraries(hc_explorer_core_tests PRIVATE hc_document_explorer_core Qt6::Test)
target_compile_options(hc_explorer_core_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_explorer_core_tests TEST PLUGINS)
add_test(NAME hc.document.explorer.core COMMAND hc_explorer_core_tests -o "${CMAKE_BINARY_DIR}/document-explorer-core-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.explorer.core PROPERTIES TIMEOUT 120)
add_dependencies(hc_check hc_explorer_core_tests)
# 다른 PC 와 SSH 의 트리: 통신을 가짜로 두고 언제 묻는지, 늦은 답과 끊김을 본다.
qt_add_executable(hc_explorer_remote_tests document/tstRemoteTree.cpp)
target_link_libraries(hc_explorer_remote_tests PRIVATE hc_document_explorer_core Qt6::Test)
target_compile_options(hc_explorer_remote_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_explorer_remote_tests TEST PLUGINS)
add_test(NAME hc.remote.12d.model COMMAND hc_explorer_remote_tests -o "${CMAKE_BINARY_DIR}/document-explorer-remote-$<CONFIG>.txt,txt")
set_tests_properties(hc.remote.12d.model PROPERTIES TIMEOUT 120 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_dependencies(hc_check hc_explorer_remote_tests)

# SQLite 문서(설계 261113 10.1): 키트 DLL · SEE 활성화, 머리 검사, 연결 · 문, SEE 왕복, 스키마, keyset 모델.
file(GLOB HC_SQLITE_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/sqlite/*.cpp")
qt_add_executable(hc_sqlite_tests ${HC_SQLITE_TEST_SOURCES})
# 쿼리 탭의 Scintilla 편집기(hc_hypereditor)는 문서 위젯 라이브러리의 이미지 확장자 표를 쓴다.
target_link_libraries(hc_sqlite_tests PRIVATE hc_sqlite_core hc_document_widgets Qt6::Test)
target_compile_options(hc_sqlite_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_sqlite_tests TEST PLUGINS)
add_test(NAME hc.document.sqlite COMMAND hc_sqlite_tests -o "${CMAKE_BINARY_DIR}/document-sqlite-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.sqlite PROPERTIES TIMEOUT 180)
add_dependencies(hc_check hc_sqlite_tests)
# SQLite 문서가 문서 창에 붙는 길: 파일 분류, F4 편집기, F3 보기 창, Ctrl+Q 빠른 보기.
qt_add_executable(hc_sqlite_view_tests document/tstSqliteView.cpp)
target_link_libraries(hc_sqlite_view_tests PRIVATE hc_document_widgets Qt6::Test)
target_compile_options(hc_sqlite_view_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_sqlite_view_tests TEST PLUGINS)
hc_deploy_document_engine(hc_sqlite_view_tests)
add_test(NAME hc.document.sqlite.view COMMAND hc_sqlite_view_tests -o "${CMAKE_BINARY_DIR}/document-sqlite-view-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.sqlite.view PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
add_dependencies(hc_check hc_sqlite_view_tests)

# HyperEditor docking (fmdock 2): document docks, tool windows, preview beside, saved layouts.
qt_add_executable(hc_document_docking_tests document/tstDocumentDocking.cpp)
target_link_libraries(hc_document_docking_tests PRIVATE hc_document_widgets hc_document_search_core Qt6::Test)
target_include_directories(hc_document_docking_tests PRIVATE "${PROJECT_SOURCE_DIR}/UniqueLibs/document/search/core")
add_dependencies(hc_document_docking_tests hc-search-index)
target_compile_options(hc_document_docking_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_document_docking_tests hc_hyperviewer_package)
hc_enable_qt_deployment(hc_document_docking_tests TEST PLUGINS)
hc_deploy_document_engine(hc_document_docking_tests)
add_test(NAME hc.document.docking COMMAND hc_document_docking_tests -o "${CMAKE_BINARY_DIR}/document-docking-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.docking PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
add_dependencies(hc_check hc_document_docking_tests)

# reStructuredText: lexer, folding and the headless Sphinx services. Each class registers itself
# (HC_RST_REGISTER_TEST) and rstTestMain.cpp runs them all; HC_RST_TEST_CLASS selects one.
file(GLOB HC_RST_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/rst/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/rst/*.hpp")
qt_add_executable(hc_rst_tests ${HC_RST_TEST_SOURCES})
target_include_directories(hc_rst_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/rst")
# hc_document_widgets: the editor classes the services attach to need the document module's symbols.
target_link_libraries(hc_rst_tests PRIVATE hc_rst_core hc_document_widgets Qt6::Test Qt6::Concurrent)
target_compile_options(hc_rst_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_rst_tests TEST PLUGINS)
hc_deploy_document_engine(hc_rst_tests)
add_test(NAME hc.document.rst COMMAND hc_rst_tests)
set_tests_properties(hc.document.rst PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
add_dependencies(hc_check hc_rst_tests)

# reStructuredText preview helper (hc-rst-preview.exe): scroll synchronisation in both directions and link
# navigation, against pages stamped like the Sphinx builder's. Needs a real screen; skipped on offscreen.
qt_add_executable(hc_rst_preview_tests document/tstRstPreviewProcess.cpp)
target_link_libraries(hc_rst_preview_tests PRIVATE hc_document_widgets Qt6::Test Qt6::Concurrent)
target_compile_options(hc_rst_preview_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_rst_preview_tests hc-rst-preview)
hc_enable_qt_deployment(hc_rst_preview_tests TEST PLUGINS)
hc_deploy_document_engine(hc_rst_preview_tests)
add_test(NAME hc.document.rst_preview COMMAND hc_rst_preview_tests -o "${CMAKE_BINARY_DIR}/document-rst-preview-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.rst_preview PROPERTIES TIMEOUT 240 RUN_SERIAL TRUE)
add_dependencies(hc_check hc_rst_preview_tests)

# The same helper showing a site for the comic lookup, with a server of this computer. Needs a real screen, too.
qt_add_executable(hc_site_browser_tests tstSiteBrowser.cpp ../UniqueLibs/comic/comicRidi.cpp ../UniqueLibs/comic/comicFound.cpp ../UniqueLibs/comic/comicName.cpp)
target_include_directories(hc_site_browser_tests PRIVATE ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_link_libraries(hc_site_browser_tests PRIVATE hc_document_widgets Qt6::Network Qt6::Test)
target_compile_options(hc_site_browser_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_site_browser_tests hc-rst-preview)
hc_enable_qt_deployment(hc_site_browser_tests TEST PLUGINS)
add_test(NAME hc.site_browser COMMAND hc_site_browser_tests -o "${CMAKE_BINARY_DIR}/site-browser-$<CONFIG>.txt,txt")
set_tests_properties(hc.site_browser PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
qt_add_executable(hc_document_p2_tests document/tstDocumentP2.cpp)
target_link_libraries(hc_document_p2_tests PRIVATE hc_document_widgets Qt6::Test Qt6::Concurrent)
target_compile_options(hc_document_p2_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_document_p2_tests hc_hyperviewer_package)
hc_enable_qt_deployment(hc_document_p2_tests TEST PLUGINS)
hc_deploy_document_engine(hc_document_p2_tests)
add_dependencies(hc_check hc_document_p2_tests)
add_test(NAME hc.document.p2 COMMAND hc_document_p2_tests -o "${CMAKE_BINARY_DIR}/document-p2-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.p2 PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
foreach(HC_DOCUMENT_DPR IN ITEMS 1 1.5 2)
    add_test(NAME hc.document.p2_dpr${HC_DOCUMENT_DPR} COMMAND "${HC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/document/Run-DocumentP0.ps1" -Executable "$<TARGET_FILE:hc_document_p2_tests>" -Dpr "${HC_DOCUMENT_DPR}" -Log "${CMAKE_BINARY_DIR}/document-p2-dpr${HC_DOCUMENT_DPR}-$<CONFIG>.txt" -TestFunctions "${HC_DOCUMENT_DPR_FUNCTIONS_2}")
    set_tests_properties(hc.document.p2_dpr${HC_DOCUMENT_DPR} PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
endforeach()

qt_add_executable(hc_document_p3_tests document/tstDocumentP3.cpp)
target_link_libraries(hc_document_p3_tests PRIVATE hc_document_widgets hc_plugin_viewer_qt hc_viewer_qt Qt6::Test Qt6::Concurrent)
target_compile_options(hc_document_p3_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_compile_definitions(hc_document_p3_tests PRIVATE HC_DOCUMENT_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/document/fixtures")
add_dependencies(hc_document_p3_tests hc_hyperviewer_package hc-plugin-host-x64 hc_sevenzip_corpus)
hc_enable_qt_deployment(hc_document_p3_tests TEST PLUGINS)
hc_deploy_document_engine(hc_document_p3_tests)
add_dependencies(hc_check hc_document_p3_tests)
add_test(NAME hc.document.p3 COMMAND hc_document_p3_tests -o "${CMAKE_BINARY_DIR}/document-p3-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.p3 PROPERTIES TIMEOUT 360 RUN_SERIAL TRUE)
foreach(HC_DOCUMENT_DPR IN ITEMS 1 1.5 2)
    add_test(NAME hc.document.p3_dpr${HC_DOCUMENT_DPR} COMMAND "${HC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/document/Run-DocumentP0.ps1" -Executable "$<TARGET_FILE:hc_document_p3_tests>" -Dpr "${HC_DOCUMENT_DPR}" -Log "${CMAKE_BINARY_DIR}/document-p3-dpr${HC_DOCUMENT_DPR}-$<CONFIG>.txt" -TestFunctions "${HC_DOCUMENT_DPR_FUNCTIONS_3}")
    set_tests_properties(hc.document.p3_dpr${HC_DOCUMENT_DPR} PROPERTIES TIMEOUT 360 RUN_SERIAL TRUE)
endforeach()

qt_add_executable(hc_document_p4_tests document/tstDocumentP4.cpp)
target_link_libraries(hc_document_p4_tests PRIVATE hc_document_open hc_document_broker Qt6::Test Qt6::Concurrent)
target_compile_options(hc_document_p4_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_document_p4_tests hc_hyperviewer_package hc-plugin-host-x64 hc_wlx_sdk_fixture)
hc_enable_qt_deployment(hc_document_p4_tests TEST PLUGINS)
add_dependencies(hc_check hc_document_p4_tests)

add_test(NAME hc.document.p4 COMMAND hc_document_p4_tests -o "${CMAKE_BINARY_DIR}/document-p4-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.p4 PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)

if(TARGET hc_smb_tests)
    # hc_epub_package: the Ctrl+Q keyboard test writes its EPUB with the product template.
    target_link_libraries(hc_smb_tests PRIVATE hc_pdfium_runtime Qt6::PrintSupport hc_epub_package)
    add_dependencies(hc_smb_tests hc_hyperviewer_package)
    foreach(HC_DOCUMENT_DPR IN ITEMS 1 1.5)
        add_test(NAME hc.document.commands_dpr${HC_DOCUMENT_DPR} COMMAND "${HC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/document/Run-DocumentCommands.ps1"
            -Executable "$<TARGET_FILE:hc_smb_tests>" -Dpr "${HC_DOCUMENT_DPR}"
            -Log "${CMAKE_BINARY_DIR}/document-commands-dpr${HC_DOCUMENT_DPR}-$<CONFIG>.txt")
        set_tests_properties(hc.document.commands_dpr${HC_DOCUMENT_DPR} PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
    endforeach()
endif()

if(TARGET hc_smb_tests)
add_test(NAME hc.document.p5 COMMAND "${HC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
    -File "${CMAKE_CURRENT_SOURCE_DIR}/document/Run-DocumentP5.ps1"
    -BuildDirectory "${CMAKE_BINARY_DIR}" -Configuration "$<CONFIG>"
    -ReportDirectory "${CMAKE_BINARY_DIR}/document-p5-$<CONFIG>")
set_tests_properties(hc.document.p5 PROPERTIES TIMEOUT 360 RUN_SERIAL TRUE)
endif()

qt_add_executable(hc_web_process_fixture WIN32 document/webProcessFixture.cpp)
target_include_directories(hc_web_process_fixture PRIVATE "${PROJECT_SOURCE_DIR}")
target_link_libraries(hc_web_process_fixture PRIVATE shell32)
set_target_properties(hc_web_process_fixture PROPERTIES HC_NATIVE_EXECUTABLE ON)
target_compile_options(hc_web_process_fixture PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)

qt_add_executable(hc_document_web_process_tests document/tstDocumentWebProcess.cpp)
target_link_libraries(hc_document_web_process_tests PRIVATE hc_document_broker Qt6::Test Qt6::Concurrent)
target_compile_options(hc_document_web_process_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_document_web_process_tests hc_web_process_fixture)
hc_enable_qt_deployment(hc_document_web_process_tests TEST)
add_dependencies(hc_check hc_document_web_process_tests)
add_test(NAME hc.document.web_process COMMAND hc_document_web_process_tests
    -o "${CMAKE_CURRENT_BINARY_DIR}/web-process-$<CONFIG>.xml,xml" -o "-,txt")
set_tests_properties(hc.document.web_process PROPERTIES TIMEOUT 45 RUN_SERIAL TRUE)

qt_add_executable(hc_hwp_runtime_sha_tests document/tstHwpRuntimeSha256.cpp)
target_include_directories(hc_hwp_runtime_sha_tests PRIVATE "${PROJECT_SOURCE_DIR}/UniqueLibs/document")
target_link_libraries(hc_hwp_runtime_sha_tests PRIVATE hc_document_broker Qt6::Test)
target_compile_options(hc_hwp_runtime_sha_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_hwp_runtime_sha_tests TEST)
add_dependencies(hc_check hc_hwp_runtime_sha_tests)
add_test(NAME hc.document.hwp_runtime_sha COMMAND hc_hwp_runtime_sha_tests
    -o "${CMAKE_CURRENT_BINARY_DIR}/hwp-runtime-sha-$<CONFIG>.xml,xml" -o "-,txt")
set_tests_properties(hc.document.hwp_runtime_sha PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE)

qt_add_executable(hc_document_web_peer_tests document/tstDocumentWebPeer.cpp
    ../UniqueLibs/document/documentWebPeer.cpp ../UniqueLibs/document/documentWebPeer.hpp)
target_include_directories(hc_document_web_peer_tests PRIVATE "${PROJECT_SOURCE_DIR}")
target_link_libraries(hc_document_web_peer_tests PRIVATE Qt6::Test Qt6::Network)
target_compile_options(hc_document_web_peer_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_document_web_peer_tests TEST)
add_dependencies(hc_document_web_peer_tests hc_web_process_fixture)
add_dependencies(hc_check hc_document_web_peer_tests)
add_test(NAME hc.document.web_peer COMMAND hc_document_web_peer_tests)
set_tests_properties(hc.document.web_peer PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE)

qt_add_executable(hc_document_async_tests document/tstDocumentAsync.cpp)
target_link_libraries(hc_document_async_tests PRIVATE hc_document_core)
target_compile_options(hc_document_async_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_check hc_document_async_tests)
add_test(NAME hc.document.async_contract COMMAND hc_document_async_tests)
set_tests_properties(hc.document.async_contract PROPERTIES TIMEOUT 30)

qt_add_executable(hc_hwp_process_tests document/tstHwpProcessBackend.cpp)
target_link_libraries(hc_hwp_process_tests PRIVATE hc_document_sdi Qt6::Test)
target_compile_options(hc_hwp_process_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_hwp_process_tests hc_web_process_fixture)
hc_enable_qt_deployment(hc_hwp_process_tests TEST PLUGINS)
add_dependencies(hc_check hc_hwp_process_tests)
add_test(NAME hc.document.hwp_process COMMAND hc_hwp_process_tests)
set_tests_properties(hc.document.hwp_process PROPERTIES TIMEOUT 45 RUN_SERIAL TRUE)

qt_add_executable(hc_hwp_sdi_tests document/tstHwpSdiWindow.cpp)
target_link_libraries(hc_hwp_sdi_tests PRIVATE hc_document_sdi hc_document_widgets Qt6::Test)
target_compile_options(hc_hwp_sdi_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_hwp_sdi_tests TEST PLUGINS)
add_dependencies(hc_check hc_hwp_sdi_tests)
add_test(NAME hc.document.hwp_sdi COMMAND hc_hwp_sdi_tests)
set_tests_properties(hc.document.hwp_sdi PROPERTIES TIMEOUT 300 RUN_SERIAL TRUE)

if(HC_ENABLE_RHWP)
    qt_add_executable(hc_hwp_load_fixture WIN32 document/hwpLoadFixture.cpp
        ../UniqueLibs/document/documentWebPeer.cpp ../UniqueLibs/document/documentWebPeer.hpp)
    target_link_libraries(hc_hwp_load_fixture PRIVATE hc_document_web Qt6::Network)
    target_compile_options(hc_hwp_load_fixture PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
    set_target_properties(hc_hwp_load_fixture PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/rhwp-fixture/$<CONFIG>")
    hc_enable_qt_deployment(hc_hwp_load_fixture TEST PLUGINS)
    qt_add_executable(hc_hwp_bundle_tests document/tstHwpBundle.cpp)
    qt_add_resources(hc_hwp_bundle_tests "office-fixtures" PREFIX "/test-office"
        BASE "document/fixtures/office" FILES document/fixtures/office/sample.docx
        document/fixtures/office/sample.xlsx document/fixtures/office/sample.pptx)
    include("${PROJECT_SOURCE_DIR}/cmake/OfficeEngine.cmake")
    foreach(Name Input IN ZIP_LISTS HC_OFFICE_NAMES HC_OFFICE_SOURCES)
        add_custom_command(TARGET hc_hwp_bundle_tests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:hc_hwp_bundle_tests>/Libs/Office"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${Input}" "$<TARGET_FILE_DIR:hc_hwp_bundle_tests>/Libs/Office/${Name}" VERBATIM)
    endforeach()
    hc_embed_rhwp_bundle(hc_hwp_bundle_tests)
    add_dependencies(hc_hwp_bundle_tests hc_web_process_fixture hc_hwp_load_fixture)
    target_compile_definitions(hc_hwp_bundle_tests PRIVATE HC_RETIREMENT_FIXTURE="$<TARGET_FILE:hc_web_process_fixture>" HC_LOAD_FIXTURE_DIR="$<TARGET_FILE_DIR:hc_hwp_load_fixture>")
    target_link_libraries(hc_hwp_bundle_tests PRIVATE hc_document_web Qt6::WebEngineWidgets Qt6::CorePrivate Qt6::Test)
    target_compile_options(hc_hwp_bundle_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
    # Keep WebEngine runtime and resources outside the ordinary product inventory.
    set_target_properties(hc_hwp_bundle_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/rhwp-tests/$<CONFIG>")
    hc_enable_qt_deployment(hc_hwp_bundle_tests TEST PLUGINS)
    add_dependencies(hc_check hc_hwp_bundle_tests)
    add_test(NAME hc.document.hwp_bundle COMMAND hc_hwp_bundle_tests)
    set_tests_properties(hc.document.hwp_bundle PROPERTIES TIMEOUT 300 RUN_SERIAL TRUE)
    qt_add_executable(hc_hwp_runtime_tests document/tstHwpRuntime.cpp)
    target_link_libraries(hc_hwp_runtime_tests PRIVATE hc_document_broker hc_document_sdi Qt6::Test)
    target_compile_options(hc_hwp_runtime_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
    target_compile_definitions(hc_hwp_runtime_tests PRIVATE HC_TEST_RHWP_RUNTIME="$<TARGET_FILE_DIR:HyperEditorWeb>")
    add_dependencies(hc_hwp_runtime_tests HyperEditorWeb)
    hc_enable_qt_deployment(hc_hwp_runtime_tests TEST PLUGINS)
    add_dependencies(hc_check hc_hwp_runtime_tests)
    if(HC_RHWP_APPROVED_MANIFEST_SHA256 STREQUAL "")
        add_test(NAME hc.document.hwp_runtime COMMAND hc_hwp_runtime_tests)
        set_tests_properties(hc.document.hwp_runtime PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
    endif()
endif()

qt_add_executable(hc_hwp_export_tests document/tstHwpExport.cpp)
target_link_libraries(hc_hwp_export_tests PRIVATE hc_document_widgets Qt6::Test)
target_compile_options(hc_hwp_export_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_hwp_export_tests TEST PLUGINS)
add_dependencies(hc_check hc_hwp_export_tests)
add_test(NAME hc.document.hwp_export COMMAND hc_hwp_export_tests)
set_tests_properties(hc.document.hwp_export PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE)

qt_add_executable(hc_hwp_input_tests document/tstHwpInputInspection.cpp)
target_link_libraries(hc_hwp_input_tests PRIVATE hc_document_broker Qt6::CorePrivate Qt6::Test)
target_compile_options(hc_hwp_input_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_hwp_input_tests TEST)
add_dependencies(hc_check hc_hwp_input_tests)
add_test(NAME hc.document.hwp_input COMMAND hc_hwp_input_tests)
set_tests_properties(hc.document.hwp_input PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE)

qt_add_executable(hc_hwp_recovery_tests document/tstHwpRecovery.cpp)
target_link_libraries(hc_hwp_recovery_tests PRIVATE hc_document_widgets Qt6::Test)
target_compile_options(hc_hwp_recovery_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_hwp_recovery_tests TEST PLUGINS)
add_dependencies(hc_check hc_hwp_recovery_tests)
add_test(NAME hc.document.hwp_recovery COMMAND hc_hwp_recovery_tests)
set_tests_properties(hc.document.hwp_recovery PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)

qt_add_executable(hc_hwp_print_tests document/tstHwpPrint.cpp)
target_link_libraries(hc_hwp_print_tests PRIVATE hc_document_broker Qt6::Widgets Qt6::Test)
target_compile_options(hc_hwp_print_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_hwp_print_tests TEST PLUGINS)
add_dependencies(hc_check hc_hwp_print_tests)
add_test(NAME hc.document.hwp_print COMMAND hc_hwp_print_tests)
set_tests_properties(hc.document.hwp_print PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE)

# MultiRoot platform and wrap-boundary regression suite (P0).
qt_add_executable(hc_scintilla_platform_tests document/tstScintillaPlatform.cpp)
target_include_directories(hc_scintilla_platform_tests PRIVATE "${PROJECT_SOURCE_DIR}/HyperEditor/src")
target_link_libraries(hc_scintilla_platform_tests PRIVATE hc_scintilla Qt6::Test psapi)
target_compile_options(hc_scintilla_platform_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_scintilla_platform_tests TEST PLUGINS)
add_dependencies(hc_check hc_scintilla_platform_tests)
add_test(NAME hc.document.scintilla_platform COMMAND hc_scintilla_platform_tests -o "${CMAKE_BINARY_DIR}/scintilla-platform-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.scintilla_platform PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)

qt_add_executable(hc_lexilla_compatibility_tests document/tstLexillaCompatibility.cpp)
target_link_libraries(hc_lexilla_compatibility_tests PRIVATE hc_scintilla hc_lexilla Qt6::Test)
target_compile_definitions(hc_lexilla_compatibility_tests PRIVATE HC_LEXER_REGISTRY="${PROJECT_SOURCE_DIR}/HyperEditor/resources/text/lexers.json")
target_compile_options(hc_lexilla_compatibility_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_lexilla_compatibility_tests TEST PLUGINS)
add_dependencies(hc_check hc_lexilla_compatibility_tests)
add_test(NAME hc.document.lexilla_compatibility COMMAND hc_lexilla_compatibility_tests -o "${CMAKE_BINARY_DIR}/lexilla-compatibility-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.lexilla_compatibility PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE)

qt_add_executable(hc_document_preferences_tests document/tstDocumentPreferences.cpp)
target_include_directories(hc_document_preferences_tests PRIVATE "${PROJECT_SOURCE_DIR}/HyperEditor")
target_link_libraries(hc_document_preferences_tests PRIVATE hc_document_widgets Qt6::Test Qt6::Network Qt6::CorePrivate)
target_compile_options(hc_document_preferences_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_document_preferences_tests TEST PLUGINS)
add_dependencies(hc_check hc_document_preferences_tests)
add_test(NAME hc.document.preferences COMMAND hc_document_preferences_tests -o "${CMAKE_BINARY_DIR}/document-preferences-$<CONFIG>.txt,txt")
# Text editor minimap: model rules with an in-memory document, then the real QTextView.
qt_add_executable(hc_text_minimap_tests document/tstTextMinimap.cpp)
target_include_directories(hc_text_minimap_tests PRIVATE "${PROJECT_SOURCE_DIR}/HyperEditor")
target_link_libraries(hc_text_minimap_tests PRIVATE hc_document_widgets Qt6::Test)
target_compile_options(hc_text_minimap_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_text_minimap_tests TEST PLUGINS)
add_dependencies(hc_check hc_text_minimap_tests)
add_test(NAME hc.document.text_minimap COMMAND hc_text_minimap_tests -o "${CMAKE_BINARY_DIR}/text-minimap-$<CONFIG>.txt,txt")
qt_add_executable(hc_text_minimap_ui_tests document/tstTextMinimapUi.cpp)
target_include_directories(hc_text_minimap_ui_tests PRIVATE "${PROJECT_SOURCE_DIR}/HyperEditor")
target_link_libraries(hc_text_minimap_ui_tests PRIVATE hc_document_widgets Qt6::Test)
target_compile_options(hc_text_minimap_ui_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_text_minimap_ui_tests TEST PLUGINS)
add_dependencies(hc_check hc_text_minimap_ui_tests)
add_test(NAME hc.document.text_minimap_ui COMMAND hc_text_minimap_ui_tests -o "${CMAKE_BINARY_DIR}/text-minimap-ui-$<CONFIG>.txt,txt")
# Large documents: searching a text snapshot on worker threads against the editor's own search.
# HC_LARGE_TEXT_TESTS=1 adds the timed run on 256 MiB.
qt_add_executable(hc_text_scale_tests document/tstTextScale.cpp)
target_include_directories(hc_text_scale_tests PRIVATE "${PROJECT_SOURCE_DIR}/HyperEditor")
target_link_libraries(hc_text_scale_tests PRIVATE hc_document_widgets Qt6::Test psapi)
target_compile_options(hc_text_scale_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_text_scale_tests TEST PLUGINS)
add_dependencies(hc_check hc_text_scale_tests)
add_test(NAME hc.document.text_scale COMMAND hc_text_scale_tests -o "${CMAKE_BINARY_DIR}/text-scale-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.text_scale PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
# Large texts: reading and attaching them, features by size, long lines in parts. HC_LARGE_TEXT_TESTS=1 adds 2 and 4 GiB.
qt_add_executable(hc_large_text_tests document/tstLargeText.cpp)
target_include_directories(hc_large_text_tests PRIVATE "${PROJECT_SOURCE_DIR}/HyperEditor")
target_link_libraries(hc_large_text_tests PRIVATE hc_document_widgets Qt6::Test Qt6::Concurrent)
target_compile_options(hc_large_text_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_large_text_tests TEST PLUGINS)
add_dependencies(hc_check hc_large_text_tests)
add_test(NAME hc.document.large_text COMMAND hc_large_text_tests -o "${CMAKE_BINARY_DIR}/large-text-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.large_text PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
# Same-word highlighting and the five colour marks of the text editor, their menus, commands and settings page.
qt_add_executable(hc_word_marks_tests document/tstWordMarks.cpp)
target_include_directories(hc_word_marks_tests PRIVATE "${PROJECT_SOURCE_DIR}/HyperEditor")
target_link_libraries(hc_word_marks_tests PRIVATE hc_document_widgets Qt6::Test Qt6::CorePrivate)
target_compile_options(hc_word_marks_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_word_marks_tests TEST PLUGINS)
add_dependencies(hc_check hc_word_marks_tests)
add_test(NAME hc.document.word_marks COMMAND hc_word_marks_tests -o "${CMAKE_BINARY_DIR}/word-marks-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.word_marks PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
set_tests_properties(hc.document.preferences PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
qt_add_executable(hc_text_codec_tests document/tstTextCodec.cpp)
target_link_libraries(hc_text_codec_tests PRIVATE hc_document_widgets Qt6::Test)
target_compile_options(hc_text_codec_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_text_codec_tests TEST PLUGINS)
add_dependencies(hc_check hc_text_codec_tests)
add_test(NAME hc.document.text_codec COMMAND hc_text_codec_tests -o "${CMAKE_BINARY_DIR}/text-codec-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.text_codec PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
qt_add_executable(hc_document_progress_tests document/tstDocumentProgress.cpp)
target_include_directories(hc_document_progress_tests PRIVATE "${PROJECT_SOURCE_DIR}/HyperEditor")
target_link_libraries(hc_document_progress_tests PRIVATE hc_document_widgets Qt6::Test Qt6::GuiPrivate)
target_compile_options(hc_document_progress_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_document_progress_tests TEST PLUGINS)
add_dependencies(hc_check hc_document_progress_tests)
add_test(NAME hc.document.progress COMMAND hc_document_progress_tests -o "${CMAKE_BINARY_DIR}/document-progress-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.progress PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE)
qt_add_executable(hc_recent_documents_tests document/tstRecentDocuments.cpp)
target_include_directories(hc_recent_documents_tests PRIVATE "${PROJECT_SOURCE_DIR}/HyperEditor")
target_link_libraries(hc_recent_documents_tests PRIVATE hc_document_widgets Qt6::Test)
target_compile_options(hc_recent_documents_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_recent_documents_tests TEST PLUGINS)
add_dependencies(hc_check hc_recent_documents_tests)
add_test(NAME hc.document.recent_documents COMMAND hc_recent_documents_tests -o "${CMAKE_BINARY_DIR}/recent-documents-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.recent_documents PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
qt_add_executable(hc_document_status_popup_tests document/tstDocumentStatusPopup.cpp)
target_link_libraries(hc_document_status_popup_tests PRIVATE hc_document_widgets Qt6::Test)
target_compile_options(hc_document_status_popup_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_document_status_popup_tests TEST PLUGINS)
add_dependencies(hc_check hc_document_status_popup_tests)
add_test(NAME hc.document.status_popup COMMAND hc_document_status_popup_tests -o "${CMAKE_BINARY_DIR}/document-status-popup-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.status_popup PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
qt_add_executable(hc_document_chrome_tests document/tstDocumentChrome.cpp)
target_include_directories(hc_document_chrome_tests PRIVATE "${PROJECT_SOURCE_DIR}/HyperEditor")
target_link_libraries(hc_document_chrome_tests PRIVATE hc_document_widgets Qt6::Test)
target_compile_options(hc_document_chrome_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_document_chrome_tests TEST PLUGINS)
hc_deploy_document_engine(hc_document_chrome_tests)
add_dependencies(hc_check hc_document_chrome_tests)
add_test(NAME hc.document.chrome COMMAND hc_document_chrome_tests -o "${CMAKE_BINARY_DIR}/document-chrome-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.chrome PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
find_package(Qt6 6.12.1 REQUIRED COMPONENTS ZlibPrivate)
qt_add_executable(hc_image_quality_tests document/tstImageQuality.cpp)
target_link_libraries(hc_image_quality_tests PRIVATE hc_image_archive_broker hc_document_widgets Qt6::Test Qt6::GuiPrivate)
target_compile_options(hc_image_quality_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
# The models lie beside the program, as in the product. The engine comes from the build's own copy, not from the network.
get_target_property(HC_UPSCALE_LIBRARIES hc_image_upscale_runtime HC_LIBRARY_FOLDERS)
target_compile_definitions(hc_image_quality_tests PRIVATE HC_UPSCALE_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/imageUpscale"
    HC_UPSCALE_RUNTIME="${CMAKE_BINARY_DIR}/image-upscale/runtime"
    HC_UPSCALE_LIBRARIES="${HC_UPSCALE_LIBRARIES}")
add_dependencies(hc_image_quality_tests hc-plugin-host-x64 hc_sevenzip_package hc_image_upscale_package)
hc_enable_qt_deployment(hc_image_quality_tests TEST PLUGINS)
hc_deploy_document_engine(hc_image_quality_tests)
add_dependencies(hc_check hc_image_quality_tests)
add_test(NAME hc.document.image_quality COMMAND hc_image_quality_tests -o "${CMAKE_BINARY_DIR}/image-quality-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.image_quality PROPERTIES TIMEOUT 300 RUN_SERIAL TRUE)
qt_add_executable(hc_image_fill_tests document/tstImageFill.cpp)
target_include_directories(hc_image_fill_tests PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/HyperEditor")
target_link_libraries(hc_image_fill_tests PRIVATE hc_hypereditor Qt6::Test)
target_compile_options(hc_image_fill_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_compile_definitions(hc_image_fill_tests PRIVATE HC_IMAGE_UPSCALE_DEPS="${HC_IMAGE_UPSCALE_DEPS}"
    HC_UPSCALE_RUNTIME="${CMAKE_BINARY_DIR}/image-upscale/fill-runtime" HC_UPSCALE_LIBRARIES="${HC_UPSCALE_LIBRARIES}")
add_dependencies(hc_image_fill_tests hc_image_upscale_package)
hc_enable_qt_deployment(hc_image_fill_tests TEST PLUGINS)
add_dependencies(hc_check hc_image_fill_tests)
add_test(NAME hc.document.image_fill COMMAND hc_image_fill_tests -o "${CMAKE_BINARY_DIR}/image-fill-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.image_fill PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
qt_add_executable(hc_image_upscale_runtime_tests document/tstImageUpscaleRuntime.cpp)
target_include_directories(hc_image_upscale_runtime_tests PRIVATE "${PROJECT_SOURCE_DIR}")
target_link_libraries(hc_image_upscale_runtime_tests PRIVATE hc_image_upscale_runtime Qt6::ZlibPrivate Qt6::Test)
target_compile_options(hc_image_upscale_runtime_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_compile_definitions(hc_image_upscale_runtime_tests PRIVATE HC_IMAGE_UPSCALE_DEPS="${HC_IMAGE_UPSCALE_DEPS}")
hc_enable_qt_deployment(hc_image_upscale_runtime_tests TEST PLUGINS)
add_dependencies(hc_check hc_image_upscale_runtime_tests)
add_test(NAME hc.document.image_upscale_runtime COMMAND hc_image_upscale_runtime_tests -o "${CMAKE_BINARY_DIR}/image-upscale-runtime-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.image_upscale_runtime PROPERTIES TIMEOUT 120)
qt_add_executable(hc_image_watermark_marks_tests document/tstImageWatermarkMarks.cpp
    ../UniqueLibs/document/imageWatermarkMarks.cpp ../UniqueLibs/document/imageWatermarkMarksLearn.cpp
    ../UniqueLibs/document/imageWatermarkMarksFit.cpp ../UniqueLibs/document/imageWatermarkMarksGroup.cpp ../UniqueLibs/document/imageWatermarkLogos.cpp
    ../UniqueLibs/document/imageWatermarkPlates.cpp ../UniqueLibs/document/imageWatermarkSites.cpp
    ../UniqueLibs/document/imageWatermarkKernels.cpp)
target_include_directories(hc_image_watermark_marks_tests PRIVATE "${PROJECT_SOURCE_DIR}" imagePerformance)
target_link_libraries(hc_image_watermark_marks_tests PRIVATE Qt6::Gui Qt6::Test)
target_compile_options(hc_image_watermark_marks_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_image_watermark_marks_tests TEST PLUGINS)
add_dependencies(hc_check hc_image_watermark_marks_tests)
add_test(NAME hc.document.image_watermark_marks COMMAND hc_image_watermark_marks_tests -o "${CMAKE_BINARY_DIR}/image-watermark-marks-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.image_watermark_marks PROPERTIES TIMEOUT 120)
qt_add_executable(hc_image_reading_tests document/tstImageReading.cpp)
target_link_libraries(hc_image_reading_tests PRIVATE Qt6::ZlibPrivate hc_image_archive_broker hc_document_widgets Qt6::Test Qt6::Concurrent Qt6::GuiPrivate jxl)
target_compile_options(hc_image_reading_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_compile_definitions(hc_image_reading_tests PRIVATE HC_IMAGE_CODEC_SOURCES="${HC_IMAGE_CODEC_ROOT}/sources")
add_dependencies(hc_image_reading_tests hc-plugin-host-x64 hc_sevenzip_package)
hc_enable_qt_deployment(hc_image_reading_tests TEST PLUGINS)
hc_deploy_document_engine(hc_image_reading_tests)
add_dependencies(hc_check hc_image_reading_tests)
add_test(NAME hc.document.image_reading COMMAND hc_image_reading_tests -o "${CMAKE_BINARY_DIR}/image-reading-$<CONFIG>.txt,txt")
set_tests_properties(hc.document.image_reading PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
qt_add_executable(hc_password_archive_tests tstPasswordArchives.cpp)
target_include_directories(hc_password_archive_tests PRIVATE ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_link_libraries(hc_password_archive_tests PRIVATE hc_passwords hc_builtin_sevenzip hc_builtin_unegg Qt6::Test)
target_compile_options(hc_password_archive_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_precompile_headers(hc_password_archive_tests PRIVATE stdafx.h)
add_dependencies(hc_password_archive_tests hc-plugin-host-x64)
if(TARGET hc_unegg_corpus)
    add_dependencies(hc_password_archive_tests hc_unegg_corpus)
endif()
hc_enable_qt_deployment(hc_password_archive_tests TEST PLUGINS)
add_test(NAME hc.password_archives COMMAND hc_password_archive_tests)
set_tests_properties(hc.password_archives PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE ENVIRONMENT "HC_UNEGG_CORPUS=${HC_UNEGG_CORPUS}")
add_dependencies(hc_check hc_password_tests hc_password_archive_tests)

qt_add_executable(hc_startup_probe startupProbe.cpp)
target_include_directories(hc_startup_probe PRIVATE ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_link_libraries(hc_startup_probe PRIVATE Qt6::Widgets user32)
target_precompile_headers(hc_startup_probe PRIVATE stdafx.h)
target_compile_options(hc_startup_probe PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_enable_qt_deployment(hc_startup_probe PLUGINS)

# These product scripts were previously outside CTest. Dependencies are explicit.
if(HC_ENABLE_LOCAL_TEST_TOOLS)
    add_test(NAME hc.ui_runtime_snapshot COMMAND "${HC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
        -File "${CMAKE_CURRENT_SOURCE_DIR}/Test-UiRuntimeSnapshots.ps1" -BuildDirectory "${CMAKE_BINARY_DIR}")
    set_tests_properties(hc.ui_runtime_snapshot PROPERTIES TIMEOUT 30)
    find_program(HC_NODE_EXECUTABLE NAMES node REQUIRED)
    foreach(HC_WEB_DEP IN ITEMS esbuild css-tree epubjs)
        if(NOT EXISTS "${PROJECT_SOURCE_DIR}/tools/epub/web/node_modules/${HC_WEB_DEP}/package.json")
            message(FATAL_ERROR "EPUB web tests require npm ci in tools/epub/web (${HC_WEB_DEP})")
        endif()
    endforeach()
    foreach(HC_WEB_TEST IN ITEMS PreviewScroll ReaderTools ReaderKeys CustomCss FontSources)
        add_test(NAME hc.epub.web.${HC_WEB_TEST}
            COMMAND "${HC_NODE_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tools/epub/web/test${HC_WEB_TEST}.mjs")
        set_tests_properties(hc.epub.web.${HC_WEB_TEST} PROPERTIES TIMEOUT 30)
    endforeach()
endif()

qt_add_executable(hc_preview_archive_tests document/tstPreviewArchive.cpp ${HC_WCX_TEST_SOURCES})
target_include_directories(hc_preview_archive_tests PRIVATE ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_link_libraries(hc_preview_archive_tests PRIVATE hc_document_widgets hc_document_broker hc_builtin_sevenzip hc_sevenzip_backend hc_wcx_backend Qt6::Test Qt6::Concurrent)
target_compile_options(hc_preview_archive_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_dependencies(hc_preview_archive_tests hc_hyperviewer_package hc-plugin-host-x64)
hc_enable_qt_deployment(hc_preview_archive_tests TEST PLUGINS)
hc_deploy_document_engine(hc_preview_archive_tests)
add_test(NAME hc.preview_archive COMMAND hc_preview_archive_tests)
set_tests_properties(hc.preview_archive PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)

qt_add_executable(hc_registry_description_tests tstRegistryDescriptions.cpp tstRegistryDescriptions.hpp)
target_include_directories(hc_registry_description_tests PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs" "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin")
target_precompile_headers(hc_registry_description_tests PRIVATE "${PROJECT_SOURCE_DIR}/commonLibs/system/registry/stdafx.h")
target_compile_options(hc_registry_description_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_registry_description_tests PRIVATE hc_registry_descriptions Qt6::Test)
add_test(NAME hc.registry.descriptions COMMAND hc_registry_description_tests)
set_tests_properties(hc.registry.descriptions PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)
hc_enable_qt_deployment(hc_registry_description_tests TEST)

qt_add_executable(hc_registry_local_policy_tests tstRegistryLocalPolicy.cpp tstRegistryLocalPolicy.hpp)
target_include_directories(hc_registry_local_policy_tests PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs" "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin")
target_precompile_headers(hc_registry_local_policy_tests PRIVATE "${PROJECT_SOURCE_DIR}/commonLibs/system/registry/stdafx.h")
target_compile_options(hc_registry_local_policy_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_registry_local_policy_tests PRIVATE hc_registry_transactions hc_file_locks Qt6::Test advapi32)
add_test(NAME hc.registry.local_policy COMMAND hc_registry_local_policy_tests)
set_tests_properties(hc.registry.local_policy PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
hc_enable_qt_deployment(hc_registry_local_policy_tests TEST)
qt_add_executable(hc_registry_autorun_native_tests tstRegistryAutorunsNative.cpp tstRegistryAutorunsNative.hpp)
target_include_directories(hc_registry_autorun_native_tests PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs" "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin")
target_precompile_headers(hc_registry_autorun_native_tests PRIVATE "${PROJECT_SOURCE_DIR}/commonLibs/system/registry/stdafx.h")
target_compile_options(hc_registry_autorun_native_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_registry_autorun_native_tests PRIVATE hc_registry_models hc_file_locks Qt6::Test advapi32)
add_test(NAME hc.registry.autorun_native COMMAND hc_registry_autorun_native_tests)
set_tests_properties(hc.registry.autorun_native PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
hc_enable_qt_deployment(hc_registry_autorun_native_tests TEST)
qt_add_executable(hc_registry_search_tests tstRegistrySearch.cpp tstRegistrySearch.hpp)
target_include_directories(hc_registry_search_tests PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs" "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin")
target_precompile_headers(hc_registry_search_tests PRIVATE "${PROJECT_SOURCE_DIR}/commonLibs/system/registry/stdafx.h")
target_compile_options(hc_registry_search_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_registry_search_tests PRIVATE hc_registry_models Qt6::Test Qt6::Gui)
add_test(NAME hc.registry.search COMMAND hc_registry_search_tests)
set_tests_properties(hc.registry.search PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)
hc_enable_qt_deployment(hc_registry_search_tests TEST PLUGINS)
# Pure environment contracts: no native registry backend or host environment mutation.
qt_add_executable(hc_environment_tests tstEnvironmentCore.cpp tstEnvironmentCore.hpp)
target_include_directories(hc_environment_tests PRIVATE ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
target_link_libraries(hc_environment_tests PRIVATE hc_system Qt6::Test)
target_precompile_headers(hc_environment_tests PRIVATE stdafx.h)
target_compile_options(hc_environment_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
add_test(NAME hc.environment COMMAND hc_environment_tests)
set_tests_properties(hc.environment PROPERTIES TIMEOUT 60)
hc_enable_qt_deployment(hc_environment_tests TEST)

qt_add_executable(hc_environment_storage_tests tstEnvironmentStorage.cpp tstEnvironmentStorage.hpp)
target_include_directories(hc_environment_storage_tests PRIVATE "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin" "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs")
target_precompile_headers(hc_environment_storage_tests PRIVATE "${PROJECT_SOURCE_DIR}/commonLibs/system/registry/stdafx.h")
target_compile_options(hc_environment_storage_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_environment_storage_tests PRIVATE hc_environment Qt6::Test Qt6::Gui)
add_test(NAME hc.environment.storage COMMAND hc_environment_storage_tests)
set_tests_properties(hc.environment.storage PROPERTIES TIMEOUT 60)
hc_enable_qt_deployment(hc_environment_storage_tests TEST PLUGINS)

qt_add_executable(hc_environment_editor_tests tstEnvironmentEditors.cpp tstEnvironmentEditors.hpp)
target_include_directories(hc_environment_editor_tests PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs" "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin")
target_precompile_headers(hc_environment_editor_tests PRIVATE "${PROJECT_SOURCE_DIR}/commonLibs/system/registry/stdafx.h")
target_compile_options(hc_environment_editor_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_environment_editor_tests PRIVATE hc_environment_editors Qt6::Test)
add_test(NAME hc.environment.editors COMMAND hc_environment_editor_tests)
set_tests_properties(hc.environment.editors PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
hc_enable_qt_deployment(hc_environment_editor_tests TEST PLUGINS)

qt_add_executable(hc_environment_process_tests tstEnvironmentProcess.cpp tstEnvironmentProcess.hpp)
target_include_directories(hc_environment_process_tests PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs" "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin")
target_precompile_headers(hc_environment_process_tests PRIVATE "${PROJECT_SOURCE_DIR}/commonLibs/system/registry/stdafx.h")
target_compile_options(hc_environment_process_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_environment_process_tests PRIVATE hc_environment_process Qt6::Test)
add_test(NAME hc.environment.process COMMAND hc_environment_process_tests)
set_tests_properties(hc.environment.process PROPERTIES TIMEOUT 60)
hc_enable_qt_deployment(hc_environment_process_tests TEST)

qt_add_executable(hc_environment_runtime_tests tstEnvironmentRuntime.cpp tstEnvironmentRuntime.hpp)
target_include_directories(hc_environment_runtime_tests PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs" "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin")
target_precompile_headers(hc_environment_runtime_tests PRIVATE "${PROJECT_SOURCE_DIR}/commonLibs/system/registry/stdafx.h")
target_compile_options(hc_environment_runtime_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_environment_runtime_tests PRIVATE hc_environment Qt6::Test)
add_test(NAME hc.environment.runtime COMMAND hc_environment_runtime_tests)
set_tests_properties(hc.environment.runtime PROPERTIES TIMEOUT 60)
hc_enable_qt_deployment(hc_environment_runtime_tests TEST)

# Explicit VM runner only: never register this native-write target in ctest.
qt_add_executable(hc_environment_vm_tests tstEnvironmentVm.cpp tstEnvironmentVm.hpp)
target_include_directories(hc_environment_vm_tests PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs" "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin")
target_precompile_headers(hc_environment_vm_tests PRIVATE "${PROJECT_SOURCE_DIR}/commonLibs/system/registry/stdafx.h")
target_compile_options(hc_environment_vm_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_compile_definitions(hc_environment_vm_tests PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(hc_environment_vm_tests PRIVATE hc_environment hc_file_locks Qt6::Test)
add_dependencies(hc_environment_vm_tests HyperCommanderAdmin)
hc_enable_qt_deployment(hc_environment_vm_tests TEST)

# Build the document clients of the shared Scintilla backend in one invocation.
add_custom_target(hc_document_backend_tests)
get_property(HC_TEST_TARGETS DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(Client IN LISTS HC_TEST_TARGETS)
    get_target_property(Links ${Client} LINK_LIBRARIES)
    if(Client MATCHES "_tests$" AND Links MATCHES "hc_(document_widgets|rst_core|sqlite_core|scintilla|document_completion)")
        add_dependencies(hc_document_backend_tests ${Client})
    endif()
endforeach()
add_dependencies(hc_document_backend_tests HyperEditor hc_hyperviewer_package hc_document_p4_tests)
