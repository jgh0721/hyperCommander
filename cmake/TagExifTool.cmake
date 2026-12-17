include_guard(GLOBAL)
string(JSON HC_EXIFTOOL_HASH GET "${TagLock}" sources ExifTool sha256)
string(SUBSTRING "${HC_EXIFTOOL_HASH}" 0 12 ExifRevision)
block()
    set(TagSources "${CMAKE_BINARY_DIR}/tags/${ExifRevision}")
    hc_tag_source(ExifTool)
    foreach(Notice IN ITEMS LICENSE Licenses_Strawberry_Perl.zip)
        configure_file("${TagSources}/ExifTool/exiftool_files/${Notice}" "${TagStage}/ExifTool/${Notice}" COPYONLY)
    endforeach()
    # Extract only the notices for the compiler runtimes in this distribution.
    set(Toolchain "${TagSources}/Strawberry/gcc-toolchain")
    file(ARCHIVE_EXTRACT INPUT "${TagStage}/ExifTool/Licenses_Strawberry_Perl.zip"
        DESTINATION "${TagSources}/Strawberry" PATTERNS
        "gcc-toolchain/gcc/COPYING3" "gcc-toolchain/gcc/COPYING.RUNTIME" "gcc-toolchain/winpthreads/COPYING")
    foreach(Notice IN ITEMS COPYING3 COPYING.RUNTIME)
        configure_file("${Toolchain}/gcc/${Notice}" "${TagStage}/ExifTool/${Notice}" COPYONLY)
    endforeach()
    configure_file("${Toolchain}/winpthreads/COPYING" "${TagStage}/ExifTool/COPYING.winpthreads" COPYONLY)
endblock()

# Keep the list of files to ship independent of the contents of the output directory.
set(HC_EXIFTOOL_ZIP "${HC_TAG_CACHE}/ExifTool-${HC_EXIFTOOL_HASH}.zip")
set(HC_EXIFTOOL_PINS "${CMAKE_BINARY_DIR}/tags/$<CONFIG>/exiftool.sha256")
