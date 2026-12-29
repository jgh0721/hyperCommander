target_sources(${Target} PRIVATE
    core/tstBookTests.cpp core/sampleBooks.hpp
    ../../HyperEditor/src/pdf/PDFRenderSession.cpp
    ../../UniqueLibs/comic/comicInfo.cpp
    ../../UniqueLibs/comic/comicName.cpp
    ../../UniqueLibs/comic/comicPages.cpp
    ../../UniqueLibs/comic/comicStore.cpp
    ../../UniqueLibs/wcxStorage.cpp
    ../../UniqueLibs/wcxMutation.cpp
    ../../UniqueLibs/nativeMaterializer.cpp
    ../../UniqueLibs/storageProviders.cpp
    ../../UniqueLibs/nativeWritableStorage.cpp
    ../../commonLibs/operations/fileOperation.cpp
    ../../commonLibs/operations/archiveOperation.cpp
    ../../commonLibs/operations/moveOperation.cpp
    ../../commonLibs/operations/jobScheduler.cpp
)
target_include_directories(${Target} PRIVATE ${PROJECT_SOURCE_DIR}/tests ${PROJECT_SOURCE_DIR}/commonLibs
    ${PROJECT_SOURCE_DIR}/HyperCommander ${PROJECT_SOURCE_DIR}/HyperEditor/src)
target_link_libraries(${Target} PRIVATE hc_builtin_sevenzip hc_sevenzip_backend hc_wcx_backend
    hc_epub_package hc_pdfium_runtime hc_sqlite_runtime)
add_dependencies(${Target} hc-plugin-host-x64)
add_custom_command(TARGET ${Target} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "$<TARGET_FILE:hc_pdfium_runtime>" "$<TARGET_FILE_DIR:${Target}>" VERBATIM)
