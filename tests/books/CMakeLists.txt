find_package(Qt6 6.12 REQUIRED COMPONENTS Test Widgets)

function(hc_add_book_test Target Library Part)
    qt_add_executable(${Target} ${Part}/stdafx.h)
    include(${Part}/sources.cmake)
    target_include_directories(${Target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/${Part})
    target_link_libraries(${Target} PRIVATE ${Library} Qt6::Test)
    target_compile_options(${Target} PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
    target_precompile_headers(${Target} PRIVATE ${Part}/stdafx.h)
    # 코어 시험도 표지용 Qt Gui를 링크하므로 플랫폼 플러그인 목록이 필요하다.
    hc_enable_qt_deployment(${Target} TEST PLUGINS)
    add_test(NAME hc.books.${Part} COMMAND ${Target})
    set_tests_properties(hc.books.${Part} PROPERTIES TIMEOUT 300
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_FONTDIR=$ENV{WINDIR}/Fonts;QT_FORCE_STDERR_LOGGING=1")
endfunction()

hc_add_book_test(hc_book_tests hc_books core)
hc_add_book_test(hc_book_ui_tests hc_books_ui ui)
