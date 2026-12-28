hc_add_workspace_test(panel SOURCES panelTests.cpp LIBRARIES hc_workspace_ui Fm::widgets Fm::style Qt6::Widgets)

# WebEngine은 실제 렌더러와 함께 가상 머신에서만 확인한다.
if(TARGET hc_smb_tests)
    find_package(Qt6 6.12 REQUIRED COMPONENTS Test OPTIONAL_COMPONENTS WebEngineWidgets)
endif()
if(TARGET hc_smb_tests AND TARGET Qt6::WebEngineWidgets)
    qt_add_executable(hc_panel_web_tests panelWeb.cpp)
    target_link_libraries(hc_panel_web_tests PRIVATE Qt6::Test Qt6::WebEngineWidgets)
    hc_enable_qt_deployment(hc_panel_web_tests TEST PLUGINS)
endif()
