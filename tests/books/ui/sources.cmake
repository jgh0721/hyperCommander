target_sources(${Target} PRIVATE
    ui/bookBoards.hpp
    ui/bookFixture.hpp
    ui/tstBookUiTests.cpp
)
target_link_libraries(${Target} PRIVATE Fm::widgets Fm::style)
