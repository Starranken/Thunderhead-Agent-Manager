#pragma once

#include <QMetaType>
#include <QString>
#include <QStringList>

namespace thunderhead::core {

// Something an agent (or the Thunderhead) wants to do. Every tool call is
// described as one of these and checked by the PermissionEnforcer before it
// runs; nothing touches files, processes, the network or money otherwise.
enum class ActionKind {
    ReadFile,
    WriteFile,
    DeleteFile,
    ListDir,
    RunCommand,
    Git,
    Network, // an HTTP request or other connection to a host
    Spend, // a paid model call or other cost
    ExternalMessage, // email, chat or any message leaving this machine
    CreateTeam, // a new project room
    ChangePermissions, // widening an agent's permission profile
    Other, // any other real-world action; always asks (e.g. request_approval)
};

QString nameOf(ActionKind kind);
QString displayName(ActionKind kind);

struct ActionRequest {
    QString agentId; // or Workspace::thunderheadRoomId() for the Thunderhead
    ActionKind kind = ActionKind::ReadFile;

    QString path; // file actions; relative paths resolve against workingDir
    QString workingDir; // RunCommand / Git; defaults to the agent's project folder
    QString program; // RunCommand: a bare program name, e.g. "pytest"
    QStringList arguments; // RunCommand / Git
    QString gitAction; // Git: "status", "commit", "push", ...
    QString host; // Network
    double costUsd = 0.0; // Spend: estimated cost
    QString providerId; // Spend: whose daily budget it comes out of
    QString summary; // one line for people, e.g. "Run pytest -q"

    // Short description for logs and approval cards.
    QString describe() const;
};

enum class Verdict {
    Allow,
    Deny,
    NeedsApproval,
};

struct Decision {
    Verdict verdict = Verdict::Deny;
    QString reason; // why, in plain language

    bool allowed() const { return verdict == Verdict::Allow; }
};

} // namespace thunderhead::core

Q_DECLARE_METATYPE(thunderhead::core::ActionRequest)
