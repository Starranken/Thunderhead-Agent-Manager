# thunderhead_core: the engine. Depends on QtCore only, never on the GUI,
# so it can later run headless behind the remote gateway.

configure_file(BuildInfo.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/core/BuildInfo.h" @ONLY)

add_library(thunderhead_core STATIC
    AppInfo.h
    AppInfo.cpp
    memory/ProjectMemory.h
    memory/ProjectMemory.cpp
    model/Entities.h
    model/Entities.cpp
    model/ExampleWorkspace.h
    model/ExampleWorkspace.cpp
    model/Topology.h
    model/Topology.cpp
    model/Workspace.h
    model/Workspace.cpp
    persistence/JsonCodec.h
    persistence/JsonCodec.cpp
    persistence/WorkspaceStore.h
    persistence/WorkspaceStore.cpp
    runtime/ActivityMonitor.h
    runtime/ActivityMonitor.cpp
)

target_include_directories(thunderhead_core
    PUBLIC
        "${PROJECT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_BINARY_DIR}/generated"
)

target_link_libraries(thunderhead_core
    PUBLIC Qt6::Core
    PRIVATE thunderhead_warnings
)
