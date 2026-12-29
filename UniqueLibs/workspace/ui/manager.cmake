# 워크스페이스 화면 담당(작업 3): 전환 화면, 메뉴 줄, 새로 만들기, 설정, 확인 창
target_sources(hc_workspace_ui PRIVATE
    ui/workspaceModel.hpp ui/workspaceModel.cpp
    ui/workspaceMarks.hpp ui/workspaceMarks.cpp
    ui/workspaceWidgets.hpp ui/workspaceWidgets.cpp
    ui/workspacePicture.hpp ui/workspacePicture.cpp
    ui/workspaceSwitcher.hpp ui/workspaceSwitcher.cpp
    ui/workspaceBar.hpp ui/workspaceBar.cpp
    ui/workspaceCreateDialog.hpp ui/workspaceCreateDialog.cpp
    ui/workspaceConfirm.hpp ui/workspaceConfirm.cpp
    ui/windowClose.hpp ui/windowClose.cpp
    ui/workspaceDrag.hpp ui/workspaceDrag.cpp
    ui/multiWindowCard.hpp ui/multiWindowCard.cpp
    ui/workspaceSettingsPage.hpp ui/workspaceSettingsPage.cpp)
# commonLibs 의 cmnIncludeLibrary.hpp 가 찾는 cmnConfig.hpp
target_include_directories(hc_workspace_ui PRIVATE "${PROJECT_SOURCE_DIR}/HyperCommander")
