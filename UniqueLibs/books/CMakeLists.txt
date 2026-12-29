# 책장 자료와 화면은 본체를 띄우지 않고 따로 시험한다.
qt_add_library(hc_books STATIC core/stdafx.h)
include(core/sources.cmake)
target_include_directories(hc_books PUBLIC ${PROJECT_SOURCE_DIR} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/core)
target_link_libraries(hc_books PUBLIC Qt6::Core Qt6::Gui PRIVATE hc_sqlite_runtime)
target_precompile_headers(hc_books PRIVATE core/stdafx.h)

qt_add_library(hc_books_ui STATIC ui/stdafx.h)
include(ui/sources.cmake)
target_include_directories(hc_books_ui PUBLIC ${PROJECT_SOURCE_DIR} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/ui)
target_link_libraries(hc_books_ui PUBLIC hc_books Qt6::Widgets PRIVATE Fm::widgets Fm::style)
target_precompile_headers(hc_books_ui PRIVATE ui/stdafx.h)

foreach(Target IN ITEMS hc_books hc_books_ui)
    target_compile_options(${Target} PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
endforeach()
