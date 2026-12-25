qt_add_executable(hc_terminal_tests tstTerminal.cpp)
target_compile_options(hc_terminal_tests PRIVATE /utf-8)
target_link_libraries(hc_terminal_tests PRIVATE hc_terminal_view Qt6::Test)
hc_enable_terminal_engine(hc_terminal_tests)
hc_enable_qt_deployment(hc_terminal_tests TEST PLUGINS)
add_test(NAME hc.remote.5b.unit COMMAND hc_terminal_tests unit)
add_test(NAME hc.remote.5b.loop COMMAND hc_terminal_tests loop selection)
set_tests_properties(hc.remote.5b.unit hc.remote.5b.loop PROPERTIES TIMEOUT 60
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_FONTDIR=$ENV{WINDIR}/Fonts")
