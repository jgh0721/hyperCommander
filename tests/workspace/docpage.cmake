# 실제 뷰어 프로세스와 키 입력은 가상 머신에서만 시험한다.
if(TARGET HyperCommander AND TARGET hc_plugin_viewer_qt)
    # CViewT가 앱의 다른 화면과 한 파일에 있으므로 연결부는 제품의 헤더와 정의로 따로 컴파일한다.
    qt_add_library(hc_docpage_check STATIC
        ../../HyperCommander/UIs/cmpPanelDocument.cpp
        ../../HyperCommander/UIs/Components/documentPage.cpp
        ../../HyperCommander/UIs/Components/documentPage.hpp)
    target_include_directories(hc_docpage_check BEFORE PRIVATE ../../HyperCommander $<TARGET_PROPERTY:HyperCommander,INCLUDE_DIRECTORIES>)
    target_compile_definitions(hc_docpage_check PRIVATE $<TARGET_PROPERTY:HyperCommander,COMPILE_DEFINITIONS>)
    target_compile_options(hc_docpage_check PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8> /bigobj)
    target_precompile_headers(hc_docpage_check PRIVATE ../../HyperCommander/stdafx.h)
    target_link_libraries(hc_docpage_check PRIVATE Qt6::Widgets)

    qt_add_executable(hc_docpage_tests docPageTests.cpp)
    target_link_libraries(hc_docpage_tests PRIVATE hc_document_open hc_plugin_viewer_qt Qt6::Test Qt6::Concurrent Fm::widgets)
    target_compile_options(hc_docpage_tests PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
    target_compile_definitions(hc_docpage_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    add_dependencies(hc_docpage_tests hc_docpage_check hc_hyperviewer_package hc-plugin-host-x64)
    hc_enable_qt_deployment(hc_docpage_tests TEST PLUGINS)
endif()
