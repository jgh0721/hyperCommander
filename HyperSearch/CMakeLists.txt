qt_add_library(hc_hypersearch_core STATIC
    core/querySyntax.cpp core/completionModel.cpp core/resultCache.cpp
    core/facetCounter.cpp core/searchScope.cpp core/refineStack.cpp core/searchHistory.cpp core/searchSettings.cpp
    ../HyperIndexer/content/textNormalize.cpp)
target_include_directories(hc_hypersearch_core PUBLIC "${PROJECT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(hc_hypersearch_core PUBLIC NOMINMAX UNICODE _UNICODE)
target_compile_options(hc_hypersearch_core PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
target_link_libraries(hc_hypersearch_core PUBLIC Qt6::Core PRIVATE hc_remote_wire)

qt_add_library(hc_hypersearch_instance STATIC runtime/searchInstance.cpp runtime/searchInstance.hpp)
target_link_libraries(hc_hypersearch_instance PUBLIC Qt6::Network PRIVATE hc_system hc_remote_wire)
target_include_directories(hc_hypersearch_instance PRIVATE "${PROJECT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(hc_hypersearch_instance PRIVATE NOMINMAX UNICODE _UNICODE WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
target_compile_options(hc_hypersearch_instance PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)

qt_add_library(hc_hypersearch_runtime STATIC
    runtime/hcBridge.cpp runtime/hcBridge.hpp
    runtime/multiIndexSession.cpp runtime/multiIndexSession.hpp
    runtime/searchSession.cpp runtime/searchSession.hpp runtime/peerAccess.cpp runtime/peerAccess.hpp
    runtime/snippetRequests.cpp runtime/snippetRequests.hpp
    runtime/previewController.cpp runtime/previewController.hpp
    widgets/previewPane.cpp widgets/previewPane.hpp
    ../UniqueLibs/inputGate.cpp ../UniqueLibs/storageProviders.cpp
    runtime/countRequests.cpp runtime/countRequests.hpp widgets/queryCompleter.cpp widgets/queryCompleter.hpp
    widgets/searchCompletion.cpp runtime/indexSession.cpp runtime/indexSession.hpp runtime/tagSearch.cpp runtime/tagSearch.hpp widgets/queryEdit.cpp widgets/queryEdit.hpp
    widgets/filterPanel.cpp widgets/filterPanel.hpp widgets/facetList.cpp widgets/facetList.hpp
    widgets/refineBar.cpp widgets/refineBar.hpp widgets/searchDocks.cpp
    widgets/searchBar.cpp widgets/peerSearch.cpp widgets/searchMenu.cpp widgets/statusStrip.cpp widgets/saveDialog.cpp
    runtime/backgroundController.cpp runtime/backgroundController.hpp runtime/notification.cpp
    widgets/resultModel.cpp widgets/resultDelegate.cpp widgets/resultView.cpp widgets/resultView.hpp
    ../UniqueLibs/shellContextMenu.cpp
    runtime/fontBinding.cpp runtime/fontBinding.hpp runtime/hcSettingsReader.cpp runtime/hcSettingsReader.hpp
    widgets/settings/listPage.cpp widgets/settings/fontPage.cpp widgets/settings/dockPage.cpp
    widgets/settings/lookPage.cpp widgets/settings/groupEditor.cpp
    runtime/settingsController.cpp runtime/settingsController.hpp
    widgets/settingsDialog.cpp widgets/settingsDialog.hpp widgets/settings/controls.cpp
    widgets/settings/generalPage.cpp widgets/settings/searchPage.cpp widgets/settings/completionPage.cpp
    widgets/settings/savedEditor.cpp widgets/settings/keysPage.cpp widgets/settings/aboutPage.cpp
    widgets/searchWindow.cpp widgets/searchWindow.hpp)
target_link_libraries(hc_hypersearch_runtime PUBLIC hc_hypersearch_core hc_hypersearch_instance hc_tag_fields Qt6::Widgets Qt6::Network fmstyle Fm::widgets Fm::filelist Fm::dock
    PRIVATE hc_remote_client hc_pair hc_document_open hc_system Qt6::Svg Qt6::Concurrent user32 wtsapi32 windowsapp shell32 ole32 uuid)
target_include_directories(hc_hypersearch_runtime PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
set_source_files_properties(../UniqueLibs/inputGate.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR};${PROJECT_SOURCE_DIR}/HyperCommanderAdmin;${PROJECT_SOURCE_DIR}/commonLibs;${PROJECT_SOURCE_DIR}/commonLibs/fmt-10.2.0/include"
    COMPILE_OPTIONS "$<$<CXX_COMPILER_ID:MSVC>:/FIWindows.h;/FIShlObj.h>")
target_compile_options(hc_hypersearch_runtime PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
target_compile_definitions(hc_hypersearch_runtime PRIVATE WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)

# 버전 리소스의 한국어 설명은 호스트의 ANSI 코드 페이지와 관계없이 UTF-8로 읽는다.
if(MSVC)
    string(APPEND CMAKE_RC_FLAGS " /c65001")
endif()
qt_add_executable(HyperSearch WIN32 main.cpp resources/HyperSearch.qrc)
target_link_libraries(HyperSearch PRIVATE hc_hypersearch_runtime)
add_dependencies(HyperSearch hc_hyperviewer_package hc-plugin-host-x64)
target_compile_options(HyperSearch PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
hc_add_version_resource(HyperSearch "파일 검색" ICON "${CMAKE_CURRENT_SOURCE_DIR}/resources/hypersearch.ico")
hc_enable_qt_deployment(HyperSearch PLUGINS)

if(BUILD_TESTING)
    find_package(Qt6 6.12 REQUIRED COMPONENTS Test)
    qt_add_executable(hc_hypersearch_core_tests
        tests/searchFixture.cpp tests/searchSamples.cpp tests/searchFixture.hpp tests/tst_querySyntax.cpp tests/tst_completer.cpp
        tests/tst_resultCache.cpp tests/tst_searchSettings.cpp tests/tst_searchScope.cpp tests/tst_refine.cpp)
    target_link_libraries(hc_hypersearch_core_tests PRIVATE hc_hypersearch_core Qt6::Test)
    target_compile_options(hc_hypersearch_core_tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    add_test(NAME hypersearch.core COMMAND hc_hypersearch_core_tests)
    hc_enable_qt_deployment(hc_hypersearch_core_tests TEST)

    qt_add_executable(hc_hypersearch_runtime_tests tests/tst_searchInstance.cpp resources/HyperSearch.qrc)
    target_link_libraries(hc_hypersearch_runtime_tests PRIVATE hc_hypersearch_runtime Qt6::Test)
    target_compile_options(hc_hypersearch_runtime_tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    add_dependencies(hc_hypersearch_runtime_tests HyperSearch)
    add_test(NAME hypersearch.runtime COMMAND hc_hypersearch_runtime_tests)
    set_tests_properties(hypersearch.runtime PROPERTIES TIMEOUT 90 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    hc_enable_qt_deployment(hc_hypersearch_runtime_tests TEST PLUGINS)

    qt_add_executable(hc_hypersearch_bridge_tests tests/tst_hcBridge.cpp)
    target_link_libraries(hc_hypersearch_bridge_tests PRIVATE hc_hypersearch_runtime Qt6::Test Qt6::Concurrent)
    target_compile_options(hc_hypersearch_bridge_tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    add_test(NAME hypersearch.bridge COMMAND hc_hypersearch_bridge_tests)
    set_tests_properties(hypersearch.bridge PROPERTIES TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    hc_enable_qt_deployment(hc_hypersearch_bridge_tests TEST PLUGINS)

    # 다른 PC 검색 화면. 색인기를 흉내 내어 어느 PC에 몇 번 물었는지까지 확인한다.
    qt_add_executable(hc_hypersearch_peer_tests tests/peer/tst_peerSearch.cpp tests/peer/peerBoards.cpp tests/peer/peerTests.hpp
        tests/peer/peerFixture.cpp tests/peer/peerFixture.hpp resources/HyperSearch.qrc)
    target_link_libraries(hc_hypersearch_peer_tests PRIVATE hc_hypersearch_runtime Qt6::Test)
    target_include_directories(hc_hypersearch_peer_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests/peer")
    target_compile_options(hc_hypersearch_peer_tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    add_test(NAME hypersearch.peer COMMAND hc_hypersearch_peer_tests)
    set_tests_properties(hypersearch.peer PROPERTIES TIMEOUT 150 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    hc_enable_qt_deployment(hc_hypersearch_peer_tests TEST PLUGINS)

    qt_add_executable(hc_hypersearch_ui_tests tests/tst_searchUi.cpp tests/tst_indexSession.cpp
        tests/tst_fonts.cpp tests/tst_settingsUi.cpp tests/tst_tagSearch.cpp tests/tst_content.cpp tests/tst_dockRefine.cpp tests/tst_preview.cpp tests/tst_queryCompleter.cpp tests/tst_resultView.cpp tests/geometryChecks.cpp tests/windowFixture.cpp tests/windowFixture.hpp tests/searchSamples.cpp resources/HyperSearch.qrc)
    target_link_libraries(hc_hypersearch_ui_tests PRIVATE hc_hypersearch_runtime Qt6::Test Qt6::Svg Qt6::CorePrivate)
    target_compile_options(hc_hypersearch_ui_tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    add_dependencies(hc_hypersearch_ui_tests hc-indexd hc_tag_core_tests hc_hyperviewer_package hc-plugin-host-x64)
    add_test(NAME hypersearch.ui COMMAND hc_hypersearch_ui_tests)
    set_tests_properties(hypersearch.ui PROPERTIES TIMEOUT 150 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    hc_enable_qt_deployment(hc_hypersearch_ui_tests TEST PLUGINS)
endif()
