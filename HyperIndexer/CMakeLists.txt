find_package(Qt6 6.12.1 REQUIRED COMPONENTS ZlibPrivate)
qt_add_library(hc_index_content STATIC content/extract.cpp content/contentIndex.cpp content/hangulTokenizer.cpp
    content/contentSniff.cpp content/extractWorker.cpp content/tagRangeSource.cpp content/legacyOffice.cpp content/hwp5Text.cpp content/rtfText.cpp)
add_dependencies(hc_index_content hc_tag_package)
target_include_directories(hc_index_content PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs"
    "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin" "${PROJECT_BINARY_DIR}/HyperCommanderBuiltInPlugin/HyperTag/$<CONFIG>")
target_precompile_headers(hc_index_content PRIVATE stdafx.h)
target_compile_options(hc_index_content PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_index_content PUBLIC hc_document_search_core hc_index_content_engine PRIVATE Qt6::Network Qt6::CorePrivate Qt6::ZlibPrivate hc_pdfium_runtime hc_epub_package shlwapi ole32 uuid advapi32 delayimp)
# 추출 워커의 고장 주입(충돌·무한 루프·메모리 한도)은 시험 빌드에만 컴파일한다. 제품 프리셋은 BUILD_TESTING이 꺼져 있다.
# 컴파일된 빌드에서도 워커를 --test-hooks로 띄운 때만 동작한다.
# 본문 색인 그림자 비교(contentShadow)도 시험 빌드에만 들어가며, 환경 변수 HC_CONTENT_SHADOW=1일 때만 켜진다.
if(BUILD_TESTING)
    target_compile_definitions(hc_index_content PRIVATE HC_EXTRACT_TEST_HOOKS=1 HC_CONTENT_SHADOW=1 HC_CONTENT_TEST_HOOKS=1)
    target_sources(hc_index_content PRIVATE content/contentShadow.cpp content/contentShadow.hpp content/contentTestHooks.hpp)
    target_include_directories(hc_index_content PRIVATE "${PROJECT_SOURCE_DIR}/tests")
    target_link_libraries(hc_index_content PRIVATE hc_content_oracle)
endif()
target_link_options(hc_index_content INTERFACE "/DELAYLOAD:pdfium.dll")

add_subdirectory("${PROJECT_SOURCE_DIR}/externalLibs/lz4" "${CMAKE_CURRENT_BINARY_DIR}/lz4")
qt_add_library(hc_index_segments STATIC segment/segmentFile.cpp)
target_include_directories(hc_index_segments PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}")
target_precompile_headers(hc_index_segments PRIVATE stdafx.h)
target_compile_options(hc_index_segments PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_index_segments PUBLIC Qt6::Core PRIVATE Qt6::Network)

qt_add_library(hc_index_content_engine STATIC
    content/textNormalize.cpp content/contentTokenizer.cpp content/contentQuery.cpp
    content/postingCodec.cpp content/bodyStore.cpp content/propsStore.cpp content/mediaCandidates.cpp
    content/contentSegmentWriter.cpp content/contentSegmentReader.cpp
    content/contentCatalog.cpp content/contentJournal.cpp content/volumeStore.cpp
    content/contentSegmentMerge.cpp content/foldPolicy.cpp)
target_include_directories(hc_index_content_engine PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}"
    "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin" "${PROJECT_SOURCE_DIR}/commonLibs")
target_precompile_headers(hc_index_content_engine PRIVATE stdafx.h)
target_compile_options(hc_index_content_engine PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_compile_definitions(hc_index_content_engine PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(hc_index_content_engine PUBLIC Qt6::Core PRIVATE Qt6::Network hc_lz4 hc_index_segments wtsapi32)

qt_add_library(hc_index_storage STATIC indexDataStorage.cpp indexDataStorage.hpp service/serviceAccess.cpp)
target_include_directories(hc_index_storage PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_precompile_headers(hc_index_storage PRIVATE stdafx.h)
target_compile_options(hc_index_storage PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_index_storage PUBLIC Qt6::Core PRIVATE Qt6::Network hc_system advapi32 shell32 ole32)

qt_add_executable(hc-indexd compat/sdk2.cpp compat/sdk3.cpp main.cpp indexServer.cpp indexServer.hpp segment/nameIndex.cpp content/contentNames.cpp collect/directoryCollector.cpp collect/mftCollector.cpp indexCatalog.cpp volumeView.cpp journal/changeJournal.cpp journal/directoryWatch.cpp
    service/indexService.cpp service/servicePipe.cpp service/queryAccess.cpp service/bridgeLauncher.cpp)
set_target_properties(hc-indexd PROPERTIES
    WIN32_EXECUTABLE TRUE
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>")
target_include_directories(hc-indexd PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_precompile_headers(hc-indexd PRIVATE stdafx.h)
target_compile_options(hc-indexd PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_sources(hc-indexd PRIVATE ../UniqueLibs/remote/peer/view/render.cpp)
target_link_libraries(hc-indexd PRIVATE Qt6::Gui hc_pdfium_runtime Qt6::Core Qt6::Network hc_index_content hc_index_storage hc_index_segments hc_system advapi32 shell32 ole32 wtsapi32 userenv)
if(BUILD_TESTING)
    target_sources(hc-indexd PRIVATE content/tagMetrics.cpp content/tagMetrics.hpp)
    target_compile_definitions(hc-indexd PRIVATE HC_TAG_METRICS)
    target_include_directories(hc-indexd PRIVATE "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin" "${PROJECT_SOURCE_DIR}/commonLibs")
    target_link_libraries(hc-indexd PRIVATE hc_builtin_tag)
    add_dependencies(hc-indexd hc-plugin-host-x64)
endif()
hc_add_version_resource(hc-indexd "HyperCommander File Indexer" ICON "${CMAKE_CURRENT_SOURCE_DIR}/resources/hc-indexd.ico")
hc_enable_qt_deployment(hc-indexd PLUGINS)
hc_deploy_document_engine(hc-indexd)
