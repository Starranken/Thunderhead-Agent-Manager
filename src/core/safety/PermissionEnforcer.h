#pragma once

#include "core/model/Entities.h"
#include "core/safety/Action.h"

#include <QObject>

namespace thunderhead::core {

class ProviderRegistry;
class SpendLedger;
class Workspace;
struct ApprovalRequest;

// The global stop. While paused, every action is denied; agent runtimes (M4)
// also watch pausedChanged() and halt what they are doing.
class SafetySwitch : public QObject {
    Q_OBJECT
public:
    explicit SafetySwitch(QObject* parent = nullptr);
    bool isPaused() const { return m_paused; }
    void setPaused(bool paused);

signals:
    void pausedChanged(bool paused);

private:
    bool m_paused = false;
};

// Decides whether an action may run, using the acting agent's permission
// profile. This is the application's enforcement point: the Thunderhead sets
// profiles, but only this code says yes.
//
// Rules, in order:
//  - paused: everything is denied;
//  - creating a team and sending messages off this machine always need approval;
//  - files: allowed inside the agent's roots (its project folder plus
//    allowedPaths), after resolving "..", relative paths and symlinks;
//    anything outside needs approval;
//  - commands: a bare program name on allowedCommands, run inside the
//    agent's roots, is allowed; anything else needs approval;
//  - git: actions on the profile are allowed, except that push (a remote
//    write) always needs approval; unknown actions are denied;
//  - network: hosts on allowedHosts (or their subdomains) are allowed;
//  - spending: allowed while the agent's spending today stays within its
//    daily limit and, for a model call, its provider's spending today stays
//    within the provider's daily budget (set by you); beyond either needs
//    approval.
class PermissionEnforcer {
public:
    PermissionEnforcer(const Workspace& workspace, const SafetySwitch* safety = nullptr,
        const SpendLedger* ledger = nullptr, const ProviderRegistry* providers = nullptr);

    Decision check(const ActionRequest& action) const;

    // Whether giving an agent `proposed` instead of its current profile needs
    // approval: anything that widens access beyond its own project folder.
    Decision checkProfileChange(const QString& agentId, const PermissionProfile& proposed) const;

    // Widens `profile` so `action` would be allowed next time ("always allow").
    // Returns false for actions that can never be granted permanently (push,
    // spending, new teams, outside messages).
    static bool grant(PermissionProfile& profile, const ActionRequest& action);
    // For an approved request marked "always allow": widens the agent's
    // profile in the workspace. Returns false if nothing could be granted.
    static bool applyRememberedGrant(Workspace& workspace, const ApprovalRequest& request);

    // Path helpers, public for tests.
    // Absolute, "..", "." and symlinks resolved (for the part that exists).
    // Returns an empty string for an invalid path.
    static QString resolvePath(const QString& path, const QString& baseDir);
    static bool isInside(const QString& resolvedPath, const QString& resolvedRoot);

    // The folders an agent may use: its project folder (if local and set)
    // and its allowedPaths, resolved.
    QStringList rootsFor(const Agent& agent) const;

private:
    Decision checkFile(const Agent& agent, const ActionRequest& action) const;
    Decision checkCommand(const Agent& agent, const ActionRequest& action) const;
    Decision checkGit(const Agent& agent, const ActionRequest& action) const;
    Decision checkNetwork(const Agent& agent, const ActionRequest& action) const;
    Decision checkSpend(const Agent& agent, const ActionRequest& action) const;
    QString projectFolder(const Agent& agent) const;
    bool insideRoots(const Agent& agent, const QString& path, const QString& base) const;

    const Workspace& m_workspace;
    const SafetySwitch* m_safety;
    const SpendLedger* m_ledger;
    const ProviderRegistry* m_providers;
};

} // namespace thunderhead::core
