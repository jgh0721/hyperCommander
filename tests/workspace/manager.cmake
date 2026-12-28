# 워크스페이스 화면 시험. HC_WORKSPACE_SHOTS 에 폴더를 주면 화면을 찍고, HC_WORKSPACE_BOARDS 의 시안과 나란히 붙인다.
# realKeys · realDrag 는 실제 창과 입력이 필요해 HC_INPUT_NATIVE_VM 이 있을 때(가상 머신)만 돈다.
hc_add_workspace_test(manager SOURCES managerTests.cpp managerSample.hpp LIBRARIES hc_workspace_ui Fm::widgets Fm::style Qt6::Widgets)
