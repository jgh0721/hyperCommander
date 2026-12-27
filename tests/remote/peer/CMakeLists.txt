hc_remote_test(9b hc_peer_engine hc_pair hc_plugin_process Qt6::Network bcrypt ws2_32 iphlpapi)
target_sources(hc_remote_9b_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/pluginHost/peer/listener.cpp
    ${PROJECT_SOURCE_DIR}/UniqueLibs/remote/peer/receiver.cpp)
target_include_directories(hc_remote_9b_tests PRIVATE $<TARGET_PROPERTY:hc_remote_ssh,INTERFACE_INCLUDE_DIRECTORIES>)
target_compile_definitions(hc_remote_9b_tests PRIVATE HC_PEER_FIXTURE=1 NOMINMAX UNICODE _UNICODE)
add_custom_command(TARGET hc_remote_9b_tests POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:Qt6::Network>" "$<TARGET_FILE_DIR:hc_remote_9b_tests>" VERBATIM)

hc_remote_test(10a hc_peer_executor)
target_compile_definitions(hc_remote_10a_tests PRIVATE NOMINMAX UNICODE _UNICODE)
hc_remote_test(10c hc_peer_executor hc_admin_native bcrypt)
target_compile_definitions(hc_remote_10c_tests PRIVATE NOMINMAX UNICODE _UNICODE)
add_test(NAME hc.remote.10c.transport COMMAND hc_remote_10b_tests job)
set_tests_properties(hc.remote.10c.transport PROPERTIES TIMEOUT 55)

hc_remote_test(10b hc_remote_fixture_client hc_peer_executor hc_peer_engine hc_pair hc_plugin_process hc_admin_native Qt6::Network bcrypt ws2_32 iphlpapi)
target_sources(hc_remote_10b_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/pluginHost/peer/listener.cpp
    ${PROJECT_SOURCE_DIR}/UniqueLibs/remote/peer/receiver.cpp)
target_include_directories(hc_remote_10b_tests PRIVATE $<TARGET_PROPERTY:hc_remote_ssh,INTERFACE_INCLUDE_DIRECTORIES>)
target_compile_definitions(hc_remote_10b_tests PRIVATE HC_PEER_FIXTURE=1 HC_PEER_BROWSE_FIXTURE=1 NOMINMAX UNICODE _UNICODE)
add_custom_command(TARGET hc_remote_10b_tests POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:Qt6::Network>" "$<TARGET_FILE_DIR:hc_remote_10b_tests>" VERBATIM)

target_link_libraries(hc_remote_10b_tests PRIVATE hc_peer_archive hc_wcx_backend)
target_sources(hc_remote_10b_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/UniqueLibs/archiveExtractJob.cpp
    ${PROJECT_SOURCE_DIR}/commonLibs/operations/moveOperation.cpp
    ${PROJECT_SOURCE_DIR}/UniqueLibs/wcxStorage.cpp
    ${PROJECT_SOURCE_DIR}/UniqueLibs/wcxMutation.cpp
    ${PROJECT_SOURCE_DIR}/UniqueLibs/nativeMaterializer.cpp
    ${PROJECT_SOURCE_DIR}/commonLibs/operations/archiveOperation.cpp)
target_include_directories(hc_remote_10b_tests PRIVATE ${PROJECT_SOURCE_DIR}/tests ${PROJECT_SOURCE_DIR}/commonLibs ${PROJECT_SOURCE_DIR}/HyperCommander)
add_dependencies(hc_remote_10b_tests hc-plugin-host-x64)
add_test(NAME hc.remote.10d.transport COMMAND hc_remote_10b_tests archive)
set_tests_properties(hc.remote.10d.transport PROPERTIES TIMEOUT 55)

add_dependencies(hc_remote_10b_tests hc_remote_loopback)
foreach(mode sparse break-up break-down corrupt corrupt-head source cancel-up cancel-down relay)
    add_test(NAME hc.remote.11a.${mode} COMMAND hc_remote_10b_tests ${mode})
    set_tests_properties(hc.remote.11a.${mode} PROPERTIES TIMEOUT 55)
endforeach()

add_test(NAME hc.remote.11a.source-up COMMAND hc_remote_10b_tests break-up change-local)
set_tests_properties(hc.remote.11a.source-up PROPERTIES TIMEOUT 55)

target_sources(hc_remote_10b_tests PRIVATE ${PROJECT_SOURCE_DIR}/UniqueLibs/remote/peer/host/reach.cpp)
find_package(Qt6 6.12 REQUIRED COMPONENTS Test)
qt_add_executable(hc_remote_9c_tests tst9c.cpp)
target_include_directories(hc_remote_9c_tests PRIVATE ${PROJECT_SOURCE_DIR}/commonLibs/remote)
target_link_libraries(hc_remote_9c_tests PRIVATE hc_peer_ui hc_remote_fixture_client Qt6::Test)
target_compile_definitions(hc_remote_9c_tests PRIVATE NOMINMAX HC_REMOTE_FIXTURE=1)
target_compile_options(hc_remote_9c_tests PRIVATE /utf-8)
hc_enable_qt_deployment(hc_remote_9c_tests TEST PLUGINS)
add_dependencies(hc_remote_9c_tests hc_remote_test_host)
add_test(NAME hc.remote.9c.view COMMAND hc_remote_9c_tests)
set_tests_properties(hc.remote.9c.view PROPERTIES TIMEOUT 55 ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_FONTDIR=C:/Windows/Fonts")
add_test(NAME hc.remote.9c.unit COMMAND hc_remote_10b_tests gateway)
add_test(NAME hc.remote.9c.loop COMMAND hc_remote_10b_tests register)
add_test(NAME hc.remote.9c.reason COMMAND hc_remote_10b_tests reason)
add_test(NAME hc.remote.9c.foreign COMMAND hc_remote_10b_tests foreign)
set_tests_properties(hc.remote.9c.loop hc.remote.9c.reason hc.remote.9c.foreign PROPERTIES TIMEOUT 55)
target_link_libraries(hc_remote_10b_tests PRIVATE hc_admin_approval hc_hypersearch_runtime hc_peer_index hc_peer_view hc_peer_edit Qt6::Gui hc_pdfium_runtime)
add_dependencies(hc_remote_10b_tests hc-indexd hc_remote_6a_tests)
add_test(NAME hc.remote.12e.index COMMAND hc_remote_10b_tests index)
set_tests_properties(hc.remote.12e.index PROPERTIES TIMEOUT 55)
add_test(NAME hc.remote.12f.merge COMMAND hc_remote_10b_tests merge)
set_tests_properties(hc.remote.12f.merge PROPERTIES TIMEOUT 120)

add_test(NAME hc.remote.12a.text COMMAND hc_remote_10b_tests text)
set_tests_properties(hc.remote.12a.text PROPERTIES TIMEOUT 90)
add_test(NAME hc.remote.12b.render COMMAND hc_remote_10b_tests render)
set_tests_properties(hc.remote.12b.render PROPERTIES TIMEOUT 90)
add_test(NAME hc.remote.12c.patch COMMAND hc_remote_10b_tests patch)
set_tests_properties(hc.remote.12c.patch PROPERTIES TIMEOUT 120)
add_test(NAME hc.remote.12c.ui COMMAND hc_remote_10b_tests save-ui)
set_tests_properties(hc.remote.12c.ui PROPERTIES TIMEOUT 90)
add_test(NAME hc.remote.12d.find COMMAND hc_remote_10b_tests find)
add_test(NAME hc.remote.12d.find-old COMMAND hc_remote_10b_tests find old)
set_tests_properties(hc.remote.12d.find hc.remote.12d.find-old PROPERTIES TIMEOUT 90)
add_test(NAME hc.remote.12d.tree COMMAND hc_remote_10b_tests tree)
add_test(NAME hc.remote.15b.explorer COMMAND hc_remote_10b_tests sphinx)
add_test(NAME hc.remote.15b.explorer-refused COMMAND hc_remote_10b_tests sphinx refused)
set_tests_properties(hc.remote.15b.explorer hc.remote.15b.explorer-refused PROPERTIES TIMEOUT 90)
set_tests_properties(hc.remote.12d.tree PROPERTIES TIMEOUT 180)

target_link_libraries(hc_remote_10b_tests PRIVATE hc_remote_shell hc_conpty)
target_sources(hc_remote_10b_tests PRIVATE ${PROJECT_SOURCE_DIR}/UniqueLibs/document/rst/sphinxBuilders.cpp)
add_executable(hc_remote_build_tool buildTool.cpp)
set_target_properties(hc_remote_build_tool PROPERTIES HC_NATIVE_EXECUTABLE ON AUTOMOC OFF)
target_compile_options(hc_remote_build_tool PRIVATE /utf-8)
target_compile_definitions(hc_remote_build_tool PRIVATE UNICODE _UNICODE NOMINMAX)
add_dependencies(hc_remote_10b_tests hc_remote_build_tool)
foreach(variant allowed denied)
    add_test(NAME hc.remote.15b.${variant} COMMAND hc_remote_10b_tests shell ${variant})
    set_tests_properties(hc.remote.15b.${variant} PROPERTIES TIMEOUT 55)
endforeach()
