# 패널 배치 위젯(CPanelTree)의 시험과, 패널을 이름으로 찾는 코드가 남지 않았는지 보는 훑기.
hc_add_workspace_test(tree SOURCES treeTests.cpp
    ../../HyperCommander/UIs/panelTree.cpp ../../HyperCommander/UIs/panelTree.hpp
    LIBRARIES hc_workspace Qt6::Widgets)
target_include_directories(hc_workspace_tree_tests PRIVATE "${PROJECT_SOURCE_DIR}/UniqueLibs/workspace" "${PROJECT_SOURCE_DIR}/HyperCommander")
target_compile_definitions(hc_workspace_tree_tests PRIVATE HC_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
