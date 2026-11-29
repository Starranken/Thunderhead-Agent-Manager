# thunderhead_gui: Qt Widgets front end. A library (not just the app target)
# so the tests can construct and inspect windows.

add_library(thunderhead_gui STATIC
    MainWindow.h
    MainWindow.cpp
    WorldView.h
    WorldView.cpp
    PlaceholderPanel.h
    PlaceholderPanel.cpp
)

target_link_libraries(thunderhead_gui
    PUBLIC
        thunderhead_core
        Qt6::Gui
        Qt6::Widgets
    PRIVATE
        thunderhead_warnings
)
