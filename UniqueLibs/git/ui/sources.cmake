# 화면 작업자마다 자기 묶음에만 파일을 더한다.
target_sources(hc_git_ui PRIVATE ui/gitUi.hpp)
include(ui/setup.cmake)
include(ui/history.cmake)
