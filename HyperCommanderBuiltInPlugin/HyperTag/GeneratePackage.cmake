cmake_minimum_required(VERSION 4.2)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ProductLayout.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ProductSigning.cmake")
foreach(REQUIRED IN ITEMS RUNTIME CORE HEIF CHROMAPRINT XMP HEADER)
    if(NOT IS_ABSOLUTE "${${REQUIRED}}")
        message(FATAL_ERROR "HyperTag requires an absolute ${REQUIRED}")
    endif()
endforeach()
set(OUTPUT "${RUNTIME}/${HC_LAYOUT_HyperTagPackage}")
set(LIBRARY "${RUNTIME}/${HC_LAYOUT_HeifLibraries}")
set(XMP_DIR "${RUNTIME}/${HC_LAYOUT_XmpLibraries}")
file(MAKE_DIRECTORY "${XMP_DIR}")
file(COPY_FILE "${XMP}" "${XMP_DIR}/hc-xmp.dll" ONLY_IF_DIFFERENT)
hc_sign_packaged_file("${XMP_DIR}/hc-xmp.dll")
file(SHA256 "${XMP_DIR}/hc-xmp.dll" XMP_HASH)
file(READ "${CMAKE_CURRENT_LIST_DIR}/../../tools/tag/source-lock.json" Lock)
string(JSON XMP_VERSION GET "${Lock}" sources XMPToolkit version)
string(JSON EXIF_VERSION GET "${Lock}" sources ExifTool version)
set(FINGERPRINT "${RUNTIME}/${HC_LAYOUT_ChromaprintLibraries}")
file(MAKE_DIRECTORY "${OUTPUT}" "${LIBRARY}" "${FINGERPRINT}")
file(COPY_FILE "${CHROMAPRINT}" "${FINGERPRINT}/chromaprint.dll" ONLY_IF_DIFFERENT)
hc_sign_packaged_file("${FINGERPRINT}/chromaprint.dll")
file(SHA256 "${FINGERPRINT}/chromaprint.dll" CHROMAPRINT_HASH)
file(COPY_FILE "${CORE}" "${OUTPUT}/hc_tag_core.dll" ONLY_IF_DIFFERENT)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DeployTagHeif.cmake")
file(COPY_FILE "${CMAKE_CURRENT_LIST_DIR}/../../tools/tag/source-lock.json" "${OUTPUT}/source-lock.json" ONLY_IF_DIFFERENT)
hc_sign_packaged_file("${OUTPUT}/hc_tag_core.dll")
file(SHA256 "${OUTPUT}/hc_tag_core.dll" CORE_HASH)
file(SHA256 "${LIBRARY}/libheif.dll" HEIF_HASH)
# The optional provider has its own binary pin. The general plugin loader must
# neither require it nor preload it as a dependency of the metadata engine.
set(MANIFEST [=[{
  "schemaVersion": 1,
  "id": "hc.builtin.hypertag",
  "version": "1.0",
  "binary": "hc_tag_core.dll",
  "sha256": "@CORE_HASH@",
  "format": "tag",
  "architecture": "x64",
  "execution": "isolated",
  "protocol": {"major": 1, "minimumMinor": 0, "maximumMinor": 0},
  "extensions": ["metadata"],
  "permissions": ["content.read", "content.write"]
}
]=])
string(CONFIGURE "${MANIFEST}" MANIFEST @ONLY)
file(CONFIGURE OUTPUT "${OUTPUT}/hypertag.json" CONTENT "${MANIFEST}" @ONLY NEWLINE_STYLE CRLF)
file(SHA256 "${OUTPUT}/hypertag.json" MANIFEST_HASH)
file(SHA256 "${OUTPUT}/source-lock.json" LOCK_HASH)
string(ASCII 239 187 191 UTF8_BOM)
file(CONFIGURE OUTPUT "${HEADER}" CONTENT [=[@UTF8_BOM@#pragma once
inline constexpr char HcBuiltinTagManifest[] = R"tag(@MANIFEST@)tag";
inline constexpr char HcBuiltinTagSha256[] = "@CORE_HASH@";
inline constexpr char HcBuiltinTagManifestSha256[] = "@MANIFEST_HASH@";
inline constexpr char HcBuiltinTagLockSha256[] = "@LOCK_HASH@";
inline constexpr char HcBuiltinHeifSha256[] = "@HEIF_HASH@";
inline constexpr char HcBuiltinXmpSha256[] = "@XMP_HASH@";
inline constexpr char HcXmpVersion[] = "@XMP_VERSION@";
inline constexpr char HcExifToolVersion[] = "@EXIF_VERSION@";
inline constexpr char HcBuiltinChromaprintSha256[] = "@CHROMAPRINT_HASH@";
]=] @ONLY NEWLINE_STYLE CRLF)
