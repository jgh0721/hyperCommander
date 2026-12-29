# The same runtime files serve F3 and F4. The native helper pins their exact bytes.
set(HC_OFFICE_ENGINE_VERSION "0.23.1")
set(HC_OFFICE_ENGINE_SOURCE "${CMAKE_CURRENT_LIST_DIR}/../tools/js/vendor/office-engine-${HC_OFFICE_ENGINE_VERSION}.js")
set(HC_OFFICE_WEB_SOURCE "${CMAKE_CURRENT_LIST_DIR}/../UniqueLibs/document")
set(HC_OFFICE_NAMES office-engine.embed.js index.html office.js editorAdapter.js LICENSE.txt THIRD_PARTY_LICENSES.txt)
set(HC_OFFICE_SOURCES "${HC_OFFICE_ENGINE_SOURCE}"
    "${HC_OFFICE_WEB_SOURCE}/office/index.html" "${HC_OFFICE_WEB_SOURCE}/office/office.js"
    "${HC_OFFICE_WEB_SOURCE}/rhwp/editorAdapter.js" "${HC_OFFICE_WEB_SOURCE}/office/LICENSE.txt"
    "${HC_OFFICE_WEB_SOURCE}/office/THIRD_PARTY_LICENSES.txt")
file(SHA256 "${HC_OFFICE_ENGINE_SOURCE}" HC_OFFICE_ENGINE_HASH)
if(NOT HC_OFFICE_ENGINE_HASH STREQUAL "d807245217c09d766b40afa400017a3434c7cd9356964952d83c0c3700c866f7")
    message(FATAL_ERROR "Office engine ${HC_OFFICE_ENGINE_VERSION} asset hash mismatch")
endif()
