# 커밋 열기 창, 이력, 파일 이력, 차이 보기.
target_sources(hc_git_ui PRIVATE
    ui/gitUi.hpp ui/gitUi.cpp
    ui/gitParts.hpp ui/gitParts.cpp
    ui/selection.hpp ui/selection.cpp
    ui/commitGraph.hpp ui/commitGraph.cpp
    ui/commitModel.hpp ui/commitModel.cpp
    ui/refWatcher.hpp ui/refWatcher.cpp
    ui/pageBase.hpp ui/pageBase.cpp
    ui/historyPage.hpp ui/historyPage.cpp
    ui/fileHistoryPage.hpp ui/fileHistoryPage.cpp
    ui/openCommitDialog.hpp ui/openCommitDialog.cpp
    ui/diffSyntax.hpp ui/diffSyntax.cpp
    ui/diffEngine.hpp ui/diffEngine.cpp
    ui/diffCanvas.hpp ui/diffCanvas.cpp
    ui/diffView.cpp
    # HyperCompare 창 전체를 끌어오지 않고 언어 판별과 구문 표만 함께 쓴다.
    "${PROJECT_SOURCE_DIR}/HyperCompare/widgets/compareSyntax.cpp"
    "${PROJECT_SOURCE_DIR}/HyperCompare/runtime/compareLanguage.cpp"
    "${PROJECT_SOURCE_DIR}/UniqueLibs/document/documentTextCodec.cpp"
    # 파일 목록과 같은 아이콘. 제품 실행 파일은 자기 것을 쓰므로 서비스가 둘이 되지 않는다.
    "${PROJECT_SOURCE_DIR}/UniqueLibs/fileIconService.cpp"
    "${PROJECT_SOURCE_DIR}/UniqueLibs/nativeIconExtractor.cpp"
)
if(MSVC AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
    target_sources(hc_git_ui PRIVATE "${PROJECT_SOURCE_DIR}/UniqueLibs/document/utf16AsciiPrefixAvx2.cpp")
    set_source_files_properties("${PROJECT_SOURCE_DIR}/UniqueLibs/document/utf16AsciiPrefixAvx2.cpp" PROPERTIES COMPILE_OPTIONS "/arch:AVX2" SKIP_PRECOMPILE_HEADERS ON)
endif()
target_link_libraries(hc_git_ui PRIVATE hc_compare_core hc_lexilla shell32 ole32)
