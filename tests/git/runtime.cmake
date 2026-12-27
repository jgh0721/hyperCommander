add_executable(hc_git_runtime_fixture runtime/fixture.cpp)
set_target_properties(hc_git_runtime_fixture PROPERTIES HC_NATIVE_EXECUTABLE TRUE AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>")
target_compile_options(hc_git_runtime_fixture PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
hc_add_git_test(runtime PLUGINS SOURCES runtime/tstGitRuntime.cpp LIBRARIES hc_git Qt6::ZlibPrivate)
target_include_directories(hc_git_runtime_tests PRIVATE "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin" "${PROJECT_SOURCE_DIR}/tests")
add_dependencies(hc_git_runtime_tests hc_git_runtime_fixture)
