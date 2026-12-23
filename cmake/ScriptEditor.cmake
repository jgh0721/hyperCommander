# A single static lexer and editor. No HyperEditor window, PDF runtime,
# document workspace, or HyperEditor.qrc is linked into HyperCommander.
set(HC_EDIT_ROOT "${PROJECT_SOURCE_DIR}/HyperEditor/src")
set(HC_SCRIPT_DIR "${PROJECT_SOURCE_DIR}/UniqueLibs/automation")
set(HC_POPUP_DIR "${PROJECT_SOURCE_DIR}/UniqueLibs/document/completion")
qt_add_library(hc_script_editor_core STATIC
    "${HC_SCRIPT_DIR}/scriptEditor.cpp" "${HC_SCRIPT_DIR}/scriptEditor.hpp"
    "${HC_SCRIPT_DIR}/luaLanguageService.cpp" "${HC_SCRIPT_DIR}/luaLanguageService.hpp"
    "${HC_SCRIPT_DIR}/scriptLexer.cpp" "${HC_SCRIPT_DIR}/scriptLexer.hpp"
    "${HC_EDIT_ROOT}/text/ScintillaQtDirectBackend.cpp"
    "${HC_EDIT_ROOT}/text/ITextEditorBackend.h"
    "${HC_EDIT_ROOT}/text/TextDocumentLoader.cpp"
    "${HC_EDIT_ROOT}/text/ScintillaEditorSettings.cpp"
    "${HC_EDIT_ROOT}/text/RstContainerLexer.cpp"
    "${HC_EDIT_ROOT}/text/RstStructure.cpp"
    "${HC_EDIT_ROOT}/text/TextLexerRegistry.cpp"
    "${HC_EDIT_ROOT}/core/ThemeManager.cpp"
    "${HC_POPUP_DIR}/completionDetailPopup.cpp"
    "${HC_POPUP_DIR}/completionPopup.cpp" "${HC_POPUP_DIR}/completionMatch.cpp")
target_include_directories(hc_script_editor_core PRIVATE "${PROJECT_SOURCE_DIR}/HyperEditor"
    "${HC_EDIT_ROOT}" "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs")
target_link_libraries(hc_script_editor_core PRIVATE hc_script_runtime hc_scintilla hc_lexilla fmstyle Fm::widgets
    Qt6::Widgets Qt6::Concurrent imm32)
target_compile_definitions(hc_script_editor_core PRIVATE MV_DIRECT_SCINTILLA_HAS_LEXILLA_LEXERS=1)
target_compile_options(hc_script_editor_core PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)

# Extract the Lua entry from the existing registry at configure time.
set(HC_LEXER_DATA "${PROJECT_SOURCE_DIR}/HyperEditor/resources/text/lexers.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${HC_LEXER_DATA}")
file(READ "${HC_LEXER_DATA}" HC_LEXERS)
string(JSON HC_COUNT LENGTH "${HC_LEXERS}" languages)
math(EXPR HC_LAST "${HC_COUNT}-1")
foreach(HC_ID RANGE ${HC_LAST})
    string(JSON HC_LANGUAGE GET "${HC_LEXERS}" languages ${HC_ID} languageId)
    if(HC_LANGUAGE STREQUAL "lua")
        string(JSON HC_LUA GET "${HC_LEXERS}" languages ${HC_ID})
        break()
    endif()
endforeach()
if(NOT DEFINED HC_LUA)
    message(FATAL_ERROR "Missing Lua lexer profile")
endif()
set(HC_LUA_JSON "${CMAKE_CURRENT_BINARY_DIR}/script/lexers.json")
file(CONFIGURE OUTPUT "${HC_LUA_JSON}" CONTENT [=[{"languages":[@HC_LUA@]}]=] @ONLY)
set_source_files_properties("${HC_LUA_JSON}" PROPERTIES QT_RESOURCE_ALIAS "text/lexers.json")
qt_add_resources(hc_script_editor_core script_lexers PREFIX "/" FILES "${HC_LUA_JSON}")
