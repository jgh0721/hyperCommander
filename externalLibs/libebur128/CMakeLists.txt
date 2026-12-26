enable_language(C)
# 1.2.6은 상태를 만들 때마다 전역 표를 다시 쓴다. 원본은 보존하고
# 빌드 사본에서만 표와 계수를 스레드별로 두어 동시 측정을 허용한다.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ebur128.c)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/ebur128.c" SOURCE)
foreach(NAME IN ITEMS relative_gate_factor minus_twenty_decibels histogram_energies histogram_energy_boundaries)
    string(REPLACE "static double ${NAME}" "static __declspec(thread) double ${NAME}" SOURCE "${SOURCE}")
endforeach()
file(CONFIGURE OUTPUT ebur128-local.c CONTENT "${SOURCE}" @ONLY)
qt_add_library(hc_ebur128 STATIC "${CMAKE_CURRENT_BINARY_DIR}/ebur128-local.c")
target_include_directories(hc_ebur128 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" PRIVATE queue)
target_compile_definitions(hc_ebur128 PRIVATE _USE_MATH_DEFINES)
set_target_properties(hc_ebur128 PROPERTIES AUTOMOC OFF AUTOUIC OFF)
