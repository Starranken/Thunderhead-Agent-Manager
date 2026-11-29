# thunderhead_core: the engine. Depends on QtCore and QtSql, never on the GUI,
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
    providers/ProviderRegistry.h
    providers/ProviderRegistry.cpp
    runtime/ActivityMonitor.h
    runtime/ActivityMonitor.cpp
    safety/Action.h
    safety/ApprovalQueue.h
    safety/ApprovalQueue.cpp
    safety/PermissionEnforcer.h
    safety/PermissionEnforcer.cpp
    secrets/SecretStore.h
    secrets/SecretStore.cpp
    spending/SpendLedger.h
    spending/SpendLedger.cpp
)

if(THUNDERHEAD_USE_QTKEYCHAIN)
    target_sources(thunderhead_core PRIVATE
        secrets/KeychainSecretStore.h
        secrets/KeychainSecretStore.cpp)
    target_compile_definitions(thunderhead_core PRIVATE THUNDERHEAD_HAVE_QTKEYCHAIN)
    target_link_libraries(thunderhead_core PRIVATE qt6keychain)
endif()

target_include_directories(thunderhead_core
    PUBLIC
        "${PROJECT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_BINARY_DIR}/generated"
)

target_link_libraries(thunderhead_core
    PUBLIC Qt6::Core Qt6::Sql
    PRIVATE thunderhead_warnings
)
