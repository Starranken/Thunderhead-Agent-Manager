# thunderhead_core: the engine. Depends on QtCore, QtSql and QtNetwork, never on the GUI,
# so it can later run headless behind the remote gateway.

configure_file(BuildInfo.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/core/BuildInfo.h" @ONLY)

add_library(thunderhead_core STATIC
    AppInfo.h
    AppInfo.cpp
    bus/MessageBus.h
    bus/MessageBus.cpp
    mcp/HttpServer.h
    mcp/HttpServer.cpp
    mcp/McpServer.h
    mcp/McpServer.cpp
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
    providers/ChatProvider.h
    providers/ChatProvider.cpp
    providers/ChatTypes.h
    providers/OpenAICompatibleProvider.h
    providers/OpenAICompatibleProvider.cpp
    providers/ModelCatalog.h
    providers/ModelCatalog.cpp
    providers/ProviderHealth.h
    providers/ProviderHealth.cpp
    providers/ProviderRegistry.h
    providers/ProviderRegistry.cpp
    runtime/ActivityMonitor.h
    runtime/ActivityMonitor.cpp
    runtime/AgentRun.h
    runtime/AgentRun.cpp
    runtime/ClaudeCodeRun.h
    runtime/ClaudeCodeRun.cpp
    runtime/RuntimeManager.h
    runtime/RuntimeManager.cpp
    runtime/TaskRun.h
    runtime/TaskRun.cpp
    safety/Action.h
    safety/ApprovalQueue.h
    safety/ApprovalQueue.cpp
    safety/PermissionEnforcer.h
    safety/PermissionEnforcer.cpp
    secrets/SecretStore.h
    secrets/SecretStore.cpp
    spending/SpendLedger.h
    spending/SpendLedger.cpp
    thunderhead/ChatLog.h
    thunderhead/ChatLog.cpp
    thunderhead/ManagementTools.h
    thunderhead/ManagementTools.cpp
    thunderhead/PermissionBridge.h
    thunderhead/PermissionBridge.cpp
    thunderhead/TaskScheduler.h
    thunderhead/TaskScheduler.cpp
    thunderhead/Thunderhead.h
    thunderhead/Thunderhead.cpp
    thunderhead/ThunderheadSession.h
    thunderhead/ThunderheadSession.cpp
    tools/ToolRuntime.h
    tools/ToolRuntime.cpp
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
    PUBLIC Qt6::Core Qt6::Sql Qt6::Network
    PRIVATE thunderhead_warnings
)
