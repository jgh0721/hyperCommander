# The same runtime files serve F3 and F4. The native helper pins their exact bytes.
set(HC_OFFICE_ENGINE_SOURCE "${CMAKE_CURRENT_LIST_DIR}/../tools/js/vendor/office-engine-0.20.0.js")
set(HC_OFFICE_WEB_SOURCE "${CMAKE_CURRENT_LIST_DIR}/../UniqueLibs/document")
set(HC_OFFICE_NAMES office-engine.embed.js index.html office.js editorAdapter.js LICENSE.txt THIRD_PARTY_LICENSES.txt)
set(HC_OFFICE_SOURCES "${HC_OFFICE_ENGINE_SOURCE}"
    "${HC_OFFICE_WEB_SOURCE}/office/index.html" "${HC_OFFICE_WEB_SOURCE}/office/office.js"
    "${HC_OFFICE_WEB_SOURCE}/rhwp/editorAdapter.js" "${HC_OFFICE_WEB_SOURCE}/office/LICENSE.txt"
    "${HC_OFFICE_WEB_SOURCE}/office/THIRD_PARTY_LICENSES.txt")
file(SHA256 "${HC_OFFICE_ENGINE_SOURCE}" HC_OFFICE_ENGINE_HASH)
if(NOT HC_OFFICE_ENGINE_HASH STREQUAL "14470e92d8e47056a30e9343e4055f4ecd68d4a2180b015797f1f16fe40c056c")
    message(FATAL_ERROR "Office engine 0.20.0 asset hash mismatch")
endif()
