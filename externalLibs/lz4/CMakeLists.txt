enable_language(C)
qt_add_library(hc_lz4 STATIC lz4.c lz4hc.c)
target_include_directories(hc_lz4 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
set_target_properties(hc_lz4 PROPERTIES AUTOMOC OFF AUTOUIC OFF)
