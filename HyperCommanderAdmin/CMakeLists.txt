qt_add_executable(HyperCommanderAdmin main.cpp ../UniqueLibs/nativeFileElevation.cpp)
qt_add_library(hc_admin_native STATIC
    ../UniqueLibs/storageProviders.cpp
    ../UniqueLibs/nativeWritableStorage.cpp
    ../commonLibs/operations/fileOperation.cpp
    ../commonLibs/operations/jobScheduler.cpp
)
target_include_directories(hc_admin_native PRIVATE "${PROJECT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs")
target_link_libraries(hc_admin_native PUBLIC Qt6::Core Advapi32 Shell32 Ole32)
target_compile_definitions(hc_admin_native PRIVATE UNICODE _UNICODE NOMINMAX)
target_compile_options(hc_admin_native PRIVATE /utf-8)
hc_add_version_resource(HyperCommanderAdmin "HyperCommander Administrator")
target_include_directories(HyperCommanderAdmin PRIVATE "${PROJECT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs")
target_link_libraries(HyperCommanderAdmin PRIVATE Qt6::Core Advapi32 Shell32 Ole32)
target_compile_definitions(HyperCommanderAdmin PRIVATE UNICODE _UNICODE NOMINMAX)
target_compile_options(HyperCommanderAdmin PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
function(hc_admin_runtime target)
    qt_add_library(${target} STATIC
        ${PROJECT_SOURCE_DIR}/HyperCommanderAdmin/service/runtime/service.cpp
        ${PROJECT_SOURCE_DIR}/HyperCommanderAdmin/service/runtime/files.cpp
        ${PROJECT_SOURCE_DIR}/HyperCommanderAdmin/service/runtime/worker.cpp
        ${PROJECT_SOURCE_DIR}/HyperCommanderAdmin/service/install/install.cpp
        ${PROJECT_SOURCE_DIR}/HyperCommanderAdmin/service/update/package.cpp)
    target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin" "${PROJECT_SOURCE_DIR}/commonLibs")
    target_compile_definitions(${target} PRIVATE UNICODE _UNICODE NOMINMAX HC_ADMIN_VERSION="${HC_PRODUCT_VERSION}")
    target_compile_options(${target} PRIVATE /utf-8)
    target_link_libraries(${target} PUBLIC hc_admin_native hc_admin_approval hc_remote_client hc_update_core advapi32 shell32 ole32 wtsapi32 userenv)
endfunction()
hc_admin_runtime(hc_admin_runtime)
target_link_libraries(HyperCommanderAdmin PRIVATE hc_admin_runtime)
hc_enable_qt_deployment(HyperCommanderAdmin)
