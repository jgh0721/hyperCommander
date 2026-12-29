find_package(Qt6 6.12.1 REQUIRED COMPONENTS ZlibPrivate)
target_sources(hc_books PRIVATE
    core/bookTypes.hpp
    core/library.hpp
    core/store.hpp
    core/media.hpp
    core/library.cpp
    core/store.cpp
    core/catalog.cpp
    core/changes.cpp
    core/transfer.cpp
    core/scanner.cpp
    core/media.cpp
    core/covers.cpp
)
target_link_libraries(hc_books PRIVATE hc_epub_package hc_pdfium_runtime Qt6::ZlibPrivate Qt6::Network advapi32)
