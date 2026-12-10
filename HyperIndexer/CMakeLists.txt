qt_add_library(hc_index_content STATIC content/extract.cpp content/contentIndex.cpp content/hangulTokenizer.cpp)
target_include_directories(hc_index_content PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_precompile_headers(hc_index_content PRIVATE stdafx.h)
target_compile_options(hc_index_content PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_index_content PUBLIC hc_document_search_core PRIVATE Qt6::Network Qt6::CorePrivate hc_pdfium_runtime hc_epub_package shlwapi ole32 uuid advapi32 delayimp)
target_link_options(hc_index_content INTERFACE "/DELAYLOAD:pdfium.dll")

qt_add_library(hc_index_storage STATIC indexDataStorage.cpp indexDataStorage.hpp service/serviceAccess.cpp)
target_include_directories(hc_index_storage PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_precompile_headers(hc_index_storage PRIVATE stdafx.h)
target_compile_options(hc_index_storage PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc_index_storage PUBLIC Qt6::Core PRIVATE Qt6::Network hc_system advapi32 shell32 ole32)

qt_add_executable(hc-indexd compat/sdk2.cpp compat/sdk3.cpp main.cpp indexServer.cpp indexServer.hpp segment/segmentFile.cpp segment/nameIndex.cpp collect/directoryCollector.cpp collect/mftCollector.cpp indexCatalog.cpp journal/changeJournal.cpp journal/directoryWatch.cpp
    service/indexService.cpp service/servicePipe.cpp service/queryAccess.cpp service/bridgeLauncher.cpp)
set_target_properties(hc-indexd PROPERTIES
    WIN32_EXECUTABLE TRUE
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>")
target_include_directories(hc-indexd PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_precompile_headers(hc-indexd PRIVATE stdafx.h)
target_compile_options(hc-indexd PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(hc-indexd PRIVATE Qt6::Core Qt6::Network hc_index_content hc_index_storage hc_system advapi32 shell32 ole32 wtsapi32 userenv)
hc_add_version_resource(hc-indexd "HyperCommander File Indexer" ICON "${CMAKE_CURRENT_SOURCE_DIR}/resources/hc-indexd.ico")
hc_enable_qt_deployment(hc-indexd)
hc_deploy_document_engine(hc-indexd)
