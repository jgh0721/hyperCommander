include(OpusSdk.cmake)
hc_resolve_opus_sdk(HC_OPUS_SDK)
# Use the Opus 9 layouts shared with pluginHost/dopusAbi.hpp in both consumers.
add_library(hc_dopus_sdk INTERFACE)
target_include_directories(hc_dopus_sdk INTERFACE "${HC_OPUS_SDK}/headers")
target_compile_definitions(hc_dopus_sdk INTERFACE VIEWERPLUGINVERSION=4 VFSPLUGINVERSION=2)

# The SDK DLL owns a top-level viewer backed by the shared document widgets.
qt_add_library(HyperViewer SHARED dopusViewerEntry.cpp viewerHostBridge.cpp viewerHostBridge.hpp HyperViewer.def)
configure_file(HyperViewer.rc.in "${CMAKE_CURRENT_BINARY_DIR}/HyperViewer.rc" @ONLY NEWLINE_STYLE CRLF)
target_sources(HyperViewer PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/HyperViewer.rc")
set_target_properties(HyperViewer PROPERTIES AUTOMOC OFF AUTOUIC OFF)
target_include_directories(HyperViewer PRIVATE ${PROJECT_SOURCE_DIR} "${CMAKE_BINARY_DIR}/HyperEditor")
target_compile_definitions(HyperViewer PRIVATE UNICODE _UNICODE)
# Qualified RHWP deployment needs room for the dedicated WebEngine process Job.
# Default and diagnostic builds retain the legacy single-process allowance.
if(HC_RHWP_PRODUCT_RUNTIME_DIRECTORY AND HC_RHWP_APPROVED_INVENTORY_SHA256)
    execute_process(COMMAND powershell -NoProfile -ExecutionPolicy Bypass
        -File "${PROJECT_SOURCE_DIR}/tools/rhwp/Test-ProductRuntime.ps1"
        -RuntimeRoot "${HC_RHWP_PRODUCT_RUNTIME_DIRECTORY}"
        -ExpectedSha256 "${HC_RHWP_APPROVED_INVENTORY_SHA256}" -AsJson
        RESULT_VARIABLE HC_RHWP_HOST_APPROVAL OUTPUT_QUIET ERROR_VARIABLE HC_RHWP_HOST_ERROR)
    if(NOT HC_RHWP_HOST_APPROVAL EQUAL 0)
        message(FATAL_ERROR "RHWP host process allowance requires a qualified runtime: ${HC_RHWP_HOST_ERROR}")
    endif()
    target_compile_definitions(HyperViewer PRIVATE HC_RHWP_HOST_RUNTIME=1)
endif()
target_compile_options(HyperViewer PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
target_link_libraries(HyperViewer PRIVATE hc_dopus_sdk hc_document_widgets hc_document_sdi Qt6::Network user32 gdi32 advapi32)
set(HC_HYPERVIEWER_PACKAGE_COMMAND "${CMAKE_COMMAND}"
    "-DVIEWER=$<TARGET_FILE:HyperViewer>"
    "-DRUNTIME=$<TARGET_FILE_DIR:HyperEditor>"
    "-DENGINE_LOCK=${PROJECT_SOURCE_DIR}/HyperEditor/source-lock.json"
    "-DPACKAGE=${HC_LAYOUT_HyperViewerPackage}"
    "-DOUTPUT=$<TARGET_FILE_DIR:HyperEditor>/${HC_LAYOUT_HyperViewerPackage}"
    ${HC_PACKAGE_SIGN_ARGS} -P "${CMAKE_CURRENT_SOURCE_DIR}/GeneratePackage.cmake")
add_custom_target(hc_hyperviewer_package ALL
    COMMAND ${HC_HYPERVIEWER_PACKAGE_COMMAND}
    DEPENDS HyperViewer HyperEditor hc_document_licenses
    VERBATIM
)
