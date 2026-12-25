qt_add_library(hc_terminal_view STATIC terminalView.cpp terminalView.hpp)
target_precompile_headers(hc_terminal_view PRIVATE stdafx.h)
target_link_libraries(hc_terminal_view PUBLIC hc_vt Fm::widgets)
target_compile_options(hc_terminal_view PRIVATE /utf-8)
