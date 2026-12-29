target_sources(hc_books_ui PRIVATE
    ui/bookPages.hpp
    ui/bookWidgets.hpp
    ui/bookWidgets.cpp
    ui/bookGrid.hpp
    ui/bookGrid.cpp
    ui/shelfPage.cpp
    ui/infoPage.cpp
    ui/bookDialogs.cpp
    ui/bookSettings.cpp
    ui/bookStates.cpp
)
target_link_libraries(hc_books_ui PRIVATE Qt6::Svg)
