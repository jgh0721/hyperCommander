hc_add_git_test(setup_ui PLUGINS SOURCES ui/tstGitSetupUi.cpp LIBRARIES hc_git_ui Fm::widgets Fm::style Qt6::Concurrent)
target_include_directories(hc_git_setup_ui_tests PRIVATE "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin" "${PROJECT_SOURCE_DIR}/tests")
