find_package(Qt6 6.12 REQUIRED COMPONENTS PrintSupport)
include("${CMAKE_CURRENT_SOURCE_DIR}/widgets/scintillaPadding.cmake")
include("${CMAKE_CURRENT_SOURCE_DIR}/runtime/semanticParser.cmake")
include("${CMAKE_CURRENT_SOURCE_DIR}/runtime/archiveCodec.cmake")
include("${CMAKE_CURRENT_SOURCE_DIR}/runtime/textRegex.cmake")
include("${CMAKE_CURRENT_SOURCE_DIR}/runtime/archiveNative.cmake")
target_sources(hc_compare_semantic_worker PRIVATE runtime/docxWorker.cpp)
target_sources(hc_compare_semantic_worker PRIVATE runtime/nativeArchive.cpp runtime/nativeArchive.hpp)

qt_add_library(hc_compare_core STATIC core/compare.cpp core/compare.hpp core/mergeModel.cpp core/mergeModel.hpp
    core/linearDiff.cpp core/linearDiff.hpp
    core/alignmentMap.cpp core/alignmentMap.hpp core/inlineDiff.cpp core/inlineDiff.hpp
    core/overviewMap.cpp core/overviewMap.hpp)
target_include_directories(hc_compare_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(hc_compare_core PRIVATE Qt6::Core)
target_precompile_headers(hc_compare_core PRIVATE stdafx.h)
target_link_libraries(hc_compare_semantic_worker PRIVATE hc_compare_core)

if(HC_BUILD_HYPERCOMPARE_ONLY)
    add_subdirectory("${PROJECT_SOURCE_DIR}/commonLibs/remote" remote)
    qt_add_library(hc_remote_ui STATIC
        "${PROJECT_SOURCE_DIR}/UniqueLibs/remote/ui/questions.cpp"
        "${PROJECT_SOURCE_DIR}/UniqueLibs/remote/ui/connections.cpp"
        "${PROJECT_SOURCE_DIR}/UniqueLibs/remote/ui/connections.hpp")
    target_compile_options(hc_remote_ui PRIVATE /utf-8)
    target_compile_definitions(hc_remote_ui PRIVATE NOMINMAX)
    target_link_libraries(hc_remote_ui PUBLIC hc_remote_wire Fm::widgets Fm::style Qt6::Widgets bcrypt)
endif()

qt_add_library(hc_compare_runtime STATIC
    runtime/compareStorage.cpp runtime/compareStorage.hpp
    runtime/binarySession.cpp runtime/binarySession.hpp
    runtime/largeText.cpp runtime/largeText.hpp
    runtime/largeTextSession.cpp
    runtime/largeTextTools.cpp
    runtime/largeTextRegex.cpp
    runtime/archiveSession.cpp
    runtime/controllerMemory.cpp runtime/controllerMemory.hpp
    runtime/guiIpc.cpp runtime/guiIpc.hpp
    runtime/gitTool.cpp runtime/gitTool.hpp
    runtime/saveRecovery.cpp runtime/saveRecovery.hpp
    runtime/inputEditing.cpp runtime/inputEditing.hpp
    runtime/semantic.cpp runtime/semantic.hpp
    runtime/compareLanguage.cpp runtime/compareLanguage.hpp
    runtime/workerFrames.cpp runtime/workerFrames.hpp
    runtime/sourceWorkerHost.cpp runtime/sourceWorkerHost.hpp runtime/sourceTree.hpp
    runtime/functionMatch.cpp
    runtime/engineRegistry.cpp runtime/engineRegistry.hpp
    runtime/workerHost.cpp runtime/workerHost.hpp
    runtime/extensionEngine.cpp runtime/extensionEngine.hpp
    runtime/requestFile.cpp runtime/requestFile.hpp
    runtime/batch.cpp runtime/batch.hpp
    runtime/directoryText.cpp runtime/directoryText.hpp
    runtime/directoryApply.cpp runtime/directoryApply.hpp
    runtime/directoryPlan.cpp runtime/directoryPlan.hpp
    runtime/directory.cpp runtime/directory.hpp
    cli/cliParser.cpp runtime/session.cpp runtime/session.hpp runtime/recompare.cpp
    runtime/decisionPlan.cpp runtime/decisionPlan.hpp
    runtime/mergeWork.cpp runtime/mergeWork.hpp
    "${PROJECT_SOURCE_DIR}/UniqueLibs/storageProviders.cpp"
    "${PROJECT_SOURCE_DIR}/UniqueLibs/nativeWritableStorage.cpp"
    "${PROJECT_SOURCE_DIR}/UniqueLibs/document/documentTextCodec.cpp"
    "${PROJECT_SOURCE_DIR}/commonLibs/document/documentSaveCoordinator.cpp"
    "${PROJECT_SOURCE_DIR}/commonLibs/operations/fileOperation.cpp"
    "${PROJECT_SOURCE_DIR}/commonLibs/operations/jobScheduler.cpp"
)
if(MSVC AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
    set(_asciiAvx2 "${PROJECT_SOURCE_DIR}/UniqueLibs/document/utf16AsciiPrefixAvx2.cpp")
    target_sources(hc_compare_runtime PRIVATE "${_asciiAvx2}")
    set_source_files_properties("${_asciiAvx2}" PROPERTIES COMPILE_OPTIONS "/arch:AVX2" SKIP_PRECOMPILE_HEADERS ON)
endif()
target_include_directories(hc_compare_runtime BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/runtime")
target_include_directories(hc_compare_runtime PUBLIC "${PROJECT_SOURCE_DIR}")
target_link_libraries(hc_compare_runtime PUBLIC hc_compare_core hc_remote_client hc_pair Qt6::Core Qt6::Network PRIVATE Qt6::Gui advapi32 shell32 ole32 uuid netapi32 mpr shlwapi)
target_link_libraries(hc_compare_runtime PRIVATE pcre2-8-static)
target_precompile_headers(hc_compare_runtime PRIVATE runtime/stdafx.h)

qt_add_library(hc_compare_widgets STATIC widgets/directoryMergeDialog.cpp widgets/directoryMergeDialog.hpp widgets/directoryView.cpp widgets/directoryView.hpp widgets/compareWindow.cpp widgets/compareWindow.hpp
    widgets/hexCompareView.cpp widgets/hexCompareView.hpp
    widgets/compareSettings.cpp widgets/compareSettings.hpp
    ../UniqueLibs/ProductDefaults_Compare.hpp
    widgets/compareCommands.cpp widgets/compareCommands.hpp
    widgets/comparePalette.cpp widgets/comparePalette.hpp
    widgets/compareSettingsDialog.cpp widgets/compareSettingsDialog.hpp
    widgets/largeTextView.cpp widgets/largeTextView.hpp
    widgets/largeTextMultiView.cpp widgets/largeTextMultiView.hpp
    widgets/largeTextSyntax.cpp widgets/largeTextSyntax.hpp
    widgets/compareSyntax.cpp widgets/compareSyntax.hpp
    widgets/saveRecoveryDialog.cpp widgets/saveRecoveryDialog.hpp
    widgets/directoryTreeModel.cpp widgets/directoryTreeModel.hpp
    widgets/guiRequestServer.cpp widgets/guiRequestServer.hpp
    widgets/chunkGutter.cpp widgets/chunkGutter.hpp
    widgets/multiPaneAlignment.cpp widgets/multiPaneAlignment.hpp
    widgets/compareInputEditing.cpp
    widgets/compareReview.cpp widgets/compareExchange.cpp
    widgets/semanticView.cpp widgets/semanticView.hpp
    widgets/imageCompareView.cpp widgets/imageCompareView.hpp
    widgets/archiveCompareView.cpp widgets/archiveCompareView.hpp widgets/extensionView.cpp widgets/extensionView.hpp
    widgets/docxCompareView.cpp widgets/docxCompareView.hpp
    widgets/mergeController.cpp widgets/mergeController.hpp widgets/scrollSynchronizer.cpp widgets/scrollSynchronizer.hpp
    widgets/findBar.cpp widgets/findBar.hpp widgets/overviewBar.cpp widgets/overviewBar.hpp)
target_link_libraries(hc_compare_widgets PUBLIC hc_compare_runtime hc_remote_ui Qt6::Widgets PRIVATE hc_scintilla hc_lexilla fmstyle Fm::widgets Qt6::Concurrent Qt6::PrintSupport)
target_precompile_headers(hc_compare_widgets PRIVATE stdafx.h)

qt_add_executable(HyperCompare WIN32 main.cpp)
target_link_libraries(HyperCompare PRIVATE hc_startup_fonts)
include("${PROJECT_SOURCE_DIR}/cmake/BundledFonts.cmake")
hc_add_bundled_fonts(HyperCompare)
target_link_libraries(HyperCompare PRIVATE hc_compare_widgets fmstyle Fm::widgets)
qt_add_executable(HyperCompareCli cliMain.cpp)
target_link_libraries(HyperCompareCli PRIVATE hc_compare_runtime hc_compare_semantic_worker Qt6::Gui)
foreach(target IN ITEMS hc_compare_core hc_compare_runtime hc_compare_widgets HyperCompare HyperCompareCli)
    target_compile_definitions(${target} PRIVATE NOMINMAX UNICODE _UNICODE)
    target_compile_options(${target} PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
endforeach()
hc_enable_qt_deployment(HyperCompare PLUGINS)
hc_enable_qt_deployment(HyperCompareCli PLUGINS)

if(BUILD_TESTING)
    find_package(Qt6 6.12 REQUIRED COMPONENTS Test)
    qt_add_executable(hc_hex_tests tests/tstHex.cpp)
    target_link_libraries(hc_hex_tests PRIVATE hc_compare_widgets fmstyle Qt6::Test)
    target_compile_options(hc_hex_tests PRIVATE /utf-8)
    target_precompile_headers(hc_hex_tests PRIVATE stdafx.h)
    add_test(NAME hypercompare.hex COMMAND hc_hex_tests)
    hc_enable_qt_deployment(hc_hex_tests TEST PLUGINS)
    qt_add_executable(hc_compare_tests tests/tstCompare.cpp)
    # SourceTree equivalence runs in process; workers use the same object code.
    target_link_libraries(hc_compare_tests PRIVATE hc_compare_runtime hc_compare_semantic_worker hc_compare_parser hc_compare_zip Qt6::Test Qt6::Gui)
    target_compile_definitions(hc_compare_tests PRIVATE NOMINMAX UNICODE _UNICODE)
    target_compile_options(hc_compare_tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    add_dependencies(hc_compare_tests HyperCompareCli HyperCompare)
    add_test(NAME hypercompare.core COMMAND hc_compare_tests -o "${CMAKE_CURRENT_BINARY_DIR}/core-results.txt,txt")
    hc_enable_qt_deployment(hc_compare_tests TEST PLUGINS)
    qt_add_executable(hc_compare_ui_tests tests/tstCompareUi.cpp)
    target_link_libraries(hc_compare_ui_tests PRIVATE hc_compare_widgets hc_scintilla hc_lexilla fmstyle Fm::widgets Qt6::Test)
    target_compile_definitions(hc_compare_ui_tests PRIVATE NOMINMAX UNICODE _UNICODE)
    target_compile_options(hc_compare_ui_tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    add_test(NAME hypercompare.ui COMMAND hc_compare_ui_tests -o "${CMAKE_CURRENT_BINARY_DIR}/ui-results.txt,txt")
    set_tests_properties(hypercompare.ui PROPERTIES TIMEOUT 300)
    hc_enable_qt_deployment(hc_compare_ui_tests TEST PLUGINS)
endif()

hc_add_version_resource(HyperCompare "HyperCompare" ICON "${PROJECT_SOURCE_DIR}/resources/app-icons/compare.ico")
hc_add_version_resource(HyperCompareCli "HyperCompare CLI" ICON "${PROJECT_SOURCE_DIR}/resources/app-icons/compare.ico")
