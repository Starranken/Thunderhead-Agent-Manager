#pragma once

#include "core/safety/Action.h"

#include <QJsonObject>
#include <QObject>
#include <QPointer>

#include <functional>

namespace thunderhead::core {

class ActivityMonitor;
class ApprovalQueue;
class McpCall;
class McpServer;
class MessageBus;
class ModelCatalog;
class PermissionBridge;
class ProviderHealth;
class ProviderRegistry;
class TaskScheduler;
class RuntimeManager;
class SafetySwitch;
class SpendLedger;
class Workspace;
struct Agent;
struct Room;
struct Task;

// Everything the Thunderhead's tools work on.
struct ThunderheadContext {
    Workspace* workspace = nullptr;
    QString workspaceDir;
    ActivityMonitor* monitor = nullptr;
    ApprovalQueue* approvals = nullptr;
    SafetySwitch* safety = nullptr;
    SpendLedger* ledger = nullptr;
    const ProviderRegistry* providers = nullptr;
    RuntimeManager* runtime = nullptr;
    MessageBus* bus = nullptr;
    TaskScheduler* scheduler = nullptr; // checked starts and chains
    ProviderHealth* health = nullptr; // are model servers up
    ModelCatalog* catalog = nullptr; // what each model is and costs
    // report_to_user: a status line in the chat.
    std::function<void(const QString& text)> reportToUser;
};

// The tools the Thunderhead manages the workspace with, served over the
// local MCP server, plus the tools agents on Claude Code get (messages, and
// the permission prompt tool). The Thunderhead decides; these tools check:
// approvals for new teams, wider permissions and new project folders go to
// the user, and nothing changes while the app is paused.
class ManagementTools : public QObject {
    Q_OBJECT
public:
    // Names of the tools agents on Claude Code use.
    static constexpr const char* kApproveTool = "approve";
    static constexpr const char* kSendMessageTool = "send_message";
    static constexpr const char* kAskTool = "ask_thunderhead";

    ManagementTools(const ThunderheadContext& context, QObject* parent = nullptr);
    ~ManagementTools() override;

    void registerOn(McpServer& server);

    // What list_workspace returns, as JSON.
    QJsonObject workspaceSummary() const;

private:
    using Handler = void (ManagementTools::*)(McpCall*);
    void listWorkspace(McpCall* call);
    void readMemory(McpCall* call);
    void updateMemory(McpCall* call);
    void createTask(McpCall* call);
    void updateTask(McpCall* call);
    void assignTask(McpCall* call);
    void stopAgent(McpCall* call);
    void moveAgent(McpCall* call);
    void createAgent(McpCall* call);
    void setPermissions(McpCall* call);
    void createTeam(McpCall* call);
    void updateProject(McpCall* call);
    void setProjectFolder(McpCall* call);
    void sendMessage(McpCall* call);
    void askThunderhead(McpCall* call);
    void vetoMessage(McpCall* call);
    void requestApproval(McpCall* call);
    void reportToUser(McpCall* call);
    void listModels(McpCall* call);
    void rateModel(McpCall* call);
    void checkProviders(McpCall* call);
    void createRole(McpCall* call);
    void updateRole(McpCall* call);

    // Starts a task now (checking its provider first), or queues it to
    // start by itself once what it depends on is done.
    void startOrQueue(McpCall* call, const QString& taskId, const QString& prefix);
    QJsonObject modelsJson(const QString& providerFilter, bool all) const;
    QStringList resolveTasks(const QJsonValue& keys, QString* error) const;

    // Lookups accept an id or (if unique) a name, case-insensitively.
    const Room* findRoom(const QString& key) const;
    const Agent* findAgent(const QString& key) const;
    const Task* findTask(const QString& key) const;
    bool refuseIfPaused(McpCall* call) const;

    // Asks the user; `then` runs with the answer unless the call is gone.
    using Then = std::function<void(McpCall* call, bool approved, const QString& note)>;
    void askUser(McpCall* call, ActionRequest action, const QString& reason, Then then);

    ThunderheadContext m_ctx;
    PermissionBridge* m_bridge = nullptr;
};

} // namespace thunderhead::core
