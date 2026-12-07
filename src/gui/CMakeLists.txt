# thunderhead_gui: Qt Widgets front end. A library (not just the app target)
# so the tests can construct and inspect windows.

add_library(thunderhead_gui STATIC
    MainWindow.h
    MainWindow.cpp
    WorldView.h
    WorldView.cpp
    dialogs/AgentDialog.h
    dialogs/AgentDialog.cpp
    dialogs/ModelsDialog.h
    dialogs/ModelsDialog.cpp
    dialogs/ProviderSettingsDialog.h
    dialogs/ProviderSettingsDialog.cpp
    panels/AgentInspector.h
    panels/AgentInspector.cpp
    panels/ApprovalCard.h
    panels/ApprovalCard.cpp
    panels/ApprovalPanel.h
    panels/ApprovalPanel.cpp
    panels/SpendingView.h
    panels/SpendingView.cpp
    panels/DebugPanel.h
    panels/DebugPanel.cpp
    panels/ProjectBoardWidget.h
    panels/ProjectBoardWidget.cpp
    panels/ThunderheadChat.h
    panels/ThunderheadChat.cpp
    world/AgentSprite.h
    world/AgentSprite.cpp
    world/HallwayItem.h
    world/HallwayItem.cpp
    world/PixelArt.h
    world/PixelArt.cpp
    world/RoomItem.h
    world/RoomItem.cpp
    world/ThunderheadSprite.h
    world/ThunderheadSprite.cpp
    world/WorldScene.h
    world/WorldScene.cpp
)

target_link_libraries(thunderhead_gui
    PUBLIC
        thunderhead_core
        Qt6::Gui
        Qt6::Widgets
    PRIVATE
        thunderhead_warnings
)
