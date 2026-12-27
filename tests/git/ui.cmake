hc_add_git_test(ui PLUGINS SOURCES ui/tstGitUi.cpp ui/photoNote.hpp ui/photoNote.cpp LIBRARIES hc_git_ui hc_compare_core Fm::widgets Fm::style Qt6::Concurrent)
target_include_directories(hc_git_ui_tests PRIVATE "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin" "${PROJECT_SOURCE_DIR}/UniqueLibs/git/ui")
