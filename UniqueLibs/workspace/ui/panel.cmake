# 패널 화면 담당(작업 6): 패널 이름과 대상 표시, 배치 메뉴, 끌어 놓는 자리, 보낼 곳 고르기, 복사 대상
target_sources(hc_workspace_ui PRIVATE
    ui/panelMove.hpp ui/panelIcons.hpp ui/panelHead.hpp ui/panelHead.cpp
    ui/panelDestination.hpp ui/panelDestination.cpp
    ui/tabDropOverlay.hpp ui/tabDropOverlay.cpp)
