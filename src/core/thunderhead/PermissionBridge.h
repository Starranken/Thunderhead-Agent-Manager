#pragma once

#include "core/safety/Action.h"

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPointer>

namespace thunderhead::core {

class ActivityMonitor;
class ApprovalQueue;
class McpCall;
class SafetySwitch;
class SpendLedger;
class Workspace;

// Claude Code's permission requests, answered by the app.
//
// Claude Code agents run with --permission-prompt-tool pointing at the MCP
// tool "approve". Whenever such an agent wants to do something its allow
// rules do not cover, Claude Code calls that tool with the tool it wants to
// use and that tool's input. The bridge turns that into an ActionRequest,
// asks the PermissionEnforcer, and answers allow or deny — after waiting
// for the user in the Approvals panel when the enforcer says so.
class PermissionBridge : public QObject {
    Q_OBJECT
public:
    // How a Claude Code tool request maps onto the app's actions.
    struct Mapping {
        ActionRequest action;
        bool allowOutright = false; // harmless (e.g. our own MCP tools)
        QString denyReason; // refused before asking anyone
        // Ask the user even if the profile would allow it (e.g. a shell
        // command line with more than one command), with this reason.
        QString askReason;
    };

    PermissionBridge(Workspace& workspace, ApprovalQueue* approvals, const SafetySwitch* safety,
        const SpendLedger* ledger, ActivityMonitor* monitor, QObject* parent = nullptr);

    // Handles one call of the approve tool: arguments {tool_name, input}.
    void handle(McpCall* call);

    // Public for tests.
    static Mapping map(const QString& agentId, const QString& projectDir, const QString& toolName,
        const QJsonObject& input);
    // A command line with shell syntax beyond a single program and its
    // arguments: chaining, pipes, redirection, substitution, variables.
    static bool isCompoundCommand(const QString& command);
    // Splits a simple command line into words (quotes group, are removed).
    static QStringList splitCommand(const QString& command);
    // The answers Claude Code expects from a permission prompt tool.
    static QString allowAnswer(const QJsonObject& input);
    static QString denyAnswer(const QString& message);

private:
    Workspace& m_workspace;
    QPointer<ApprovalQueue> m_approvals;
    const SafetySwitch* m_safety;
    const SpendLedger* m_ledger;
    QPointer<ActivityMonitor> m_monitor;
};

} // namespace thunderhead::core
