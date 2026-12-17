qt_add_library(hc_tag_core SHARED core/tagApi.cpp core/api.h
    core/providers/copyWriter.cpp core/providers/providers.cpp core/providers/audioTagLib.cpp core/providers/videoMediaInfo.cpp
    core/providers/imageWic.cpp core/providers/imageTinyExif.cpp core/providers/imageHeif.cpp
    core/providers/rawLibRaw.cpp core/providers/xmpSidecar.cpp)
target_include_directories(hc_tag_core PRIVATE $<TARGET_PROPERTY:hc_tag_heif,INCLUDE_DIRECTORIES>)
target_compile_definitions(hc_tag_core PRIVATE HC_TAG_EXPORTS)
set_target_properties(hc_tag_core PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tags/core/$<CONFIG>")
target_link_libraries(hc_tag_core PRIVATE Qt6::Core hc_tag_deps windowscodecs ole32)
hc_add_version_resource(hc_tag_core "HyperCommander Tag Engine")

set(PIN_HEADER "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/hcTagManifest.hpp")
set(EXIF_HEADER "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/hcExifToolFiles.hpp")
set(EXIF_DEPLOY "${PROJECT_SOURCE_DIR}/cmake/DeployTagExifTool.cmake")
add_custom_command(OUTPUT "${EXIF_HEADER}" "${HC_EXIFTOOL_PINS}"
    COMMAND "${CMAKE_COMMAND}" "-DARCHIVE=${HC_EXIFTOOL_ZIP}" "-DRUNTIME=${CMAKE_BINARY_DIR}/$<CONFIG>"
        "-DHEADER=${EXIF_HEADER}" "-DPINS=${HC_EXIFTOOL_PINS}" ${HC_PACKAGE_SIGN_ARGS} -P "${EXIF_DEPLOY}"
    DEPENDS "${EXIF_DEPLOY}" "${HC_EXIFTOOL_ZIP}" "${HC_TAG_LOCK}" "${PROJECT_SOURCE_DIR}/commonLibs/layout/productLayout.hpp"
    VERBATIM)
set(PACKAGE_COMMAND "${CMAKE_COMMAND}"
    "-DXMP=$<TARGET_FILE:hc-xmp>" "-DCORE=$<TARGET_FILE:hc_tag_core>" "-DHEIF=$<TARGET_FILE:heif>" "-DCHROMAPRINT=$<TARGET_FILE:chromaprint>"
    "-DRUNTIME=${CMAKE_BINARY_DIR}/$<CONFIG>" "-DHEADER=${PIN_HEADER}"
    ${HC_PACKAGE_SIGN_ARGS} -P "${CMAKE_CURRENT_SOURCE_DIR}/GeneratePackage.cmake")
add_custom_command(OUTPUT "${PIN_HEADER}" COMMAND ${PACKAGE_COMMAND}
    DEPENDS hc_tag_core heif chromaprint hc-xmp GeneratePackage.cmake "${PROJECT_SOURCE_DIR}/cmake/DeployTagHeif.cmake" "${HC_TAG_LOCK}" VERBATIM)
add_custom_target(hc_tag_package COMMAND ${PACKAGE_COMMAND} DEPENDS "${PIN_HEADER}" "${EXIF_HEADER}" "${HC_EXIFTOOL_PINS}" VERBATIM)

qt_add_library(hc_builtin_tag STATIC builtin/builtinTag.cpp builtin/builtinTag.hpp)
target_include_directories(hc_builtin_tag PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>")
target_link_libraries(hc_builtin_tag PUBLIC hc_plugin_process)
qt_add_library(hc_tag_fields STATIC builtin/tagReader.cpp builtin/tagReader.hpp
    "${PROJECT_SOURCE_DIR}/commonLibs/meta/metaStore.cpp"
    "${PROJECT_SOURCE_DIR}/commonLibs/meta/journalStore.cpp"
    "${PROJECT_SOURCE_DIR}/UniqueLibs/meta/metaService.cpp"
    "${PROJECT_SOURCE_DIR}/UniqueLibs/meta/compositeMetaStore.cpp"
    "${PROJECT_SOURCE_DIR}/UniqueLibs/meta/tagHostPool.cpp"
    "${PROJECT_SOURCE_DIR}/UniqueLibs/meta/tagFields.cpp"
    "${PROJECT_SOURCE_DIR}/UniqueLibs/meta/tagFields.hpp")
target_link_libraries(hc_tag_fields PUBLIC hc_builtin_tag hc_sqlite_runtime Qt6::Network advapi32)
add_dependencies(hc_builtin_tag hc_tag_package)
qt_add_library(hc_tag_backend STATIC backend/tagHostService.cpp backend/tagHostService.hpp)
target_link_libraries(hc_tag_backend PUBLIC hc_builtin_tag hc_tag_heif PRIVATE ole32)
target_link_libraries(hc-plugin-host-x64 PRIVATE hc_tag_backend)
if(BUILD_TESTING)
    target_compile_definitions(hc_tag_fields PRIVATE HC_TAG_METRICS)
    target_compile_definitions(hc_tag_core PRIVATE HC_TAG_METRICS)
    target_compile_definitions(hc_tag_backend PRIVATE HC_TAG_METRICS)
endif()
foreach(Target IN ITEMS hc_tag_core hc_builtin_tag hc_tag_backend hc_tag_fields)
    target_include_directories(${Target} PRIVATE "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin" "${PROJECT_SOURCE_DIR}/commonLibs")
    target_compile_options(${Target} PRIVATE /utf-8)
endforeach()
