# 상태 담당(작업 2)
target_sources(hc_workspace PRIVATE
    layoutTree.hpp layoutTree.cpp draftStore.hpp draftStore.cpp
    draftKeeper.hpp draftKeeper.cpp sessionWriter.hpp sessionWriter.cpp
    taskbarMenu.hpp taskbarMenu.cpp
    windowPlace.hpp windowPlace.cpp closedWorkspaces.hpp closedWorkspaces.cpp
    workspaceState.hpp workspaceState.cpp workspaceSettings.hpp workspaceMenu.hpp
    ../qtWorkspaceState.hpp ../qtWorkspaceState.cpp)
target_include_directories(hc_workspace PRIVATE "${PROJECT_SOURCE_DIR}/HyperCommander")
target_link_libraries(hc_workspace PUBLIC Qt6::Gui PRIVATE ole32 shell32 propsys uuid)
if(TARGET hc_remote_wire)
    target_link_libraries(hc_workspace PRIVATE hc_remote_wire)
else()
    # 작은 시험 프로젝트에서도 기존 탭의 원격 위치를 같은 코드로 읽는다.
    target_include_directories(hc_workspace BEFORE PRIVATE "${PROJECT_SOURCE_DIR}/commonLibs/remote")
    target_sources(hc_workspace PRIVATE ../../commonLibs/remote/path/location.cpp ../../commonLibs/remote/wire/protocol.cpp)
endif()
