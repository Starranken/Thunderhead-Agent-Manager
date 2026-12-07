#include "core/safety/PermissionEnforcer.h"

#include "core/model/Workspace.h"
#include "core/providers/ProviderRegistry.h"
#include "core/safety/ApprovalQueue.h"
#include "core/spending/SpendLedger.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>

namespace thunderhead::core {

namespace {

QString tr(const char* text)
{
    return QCoreApplication::translate("PermissionEnforcer", text);
}

Decision allow(const QString& reason = {})
{
    return { Verdict::Allow, reason };
}
Decision deny(const QString& reason)
{
    return { Verdict::Deny, reason };
}
Decision ask(const QString& reason)
{
    return { Verdict::NeedsApproval, reason };
}

#ifdef Q_OS_WIN
constexpr Qt::CaseSensitivity kPathCase = Qt::CaseInsensitive;
#else
constexpr Qt::CaseSensitivity kPathCase = Qt::CaseSensitive;
#endif

// Git actions that write to another machine.
bool isRemoteWrite(const QString& gitAction)
{
    return gitAction == QLatin1String("push");
}

#ifdef Q_OS_WIN
// Follows directory junctions and symbolic links in an existing path, one
// component at a time. Shortcuts (.lnk) are deliberately not followed: the
// file system does not follow them either, so a path through a shortcut is
// just a file. Returns an empty string after too many links (a loop).
QString followWindowsLinks(const QString& existingPath)
{
    QString path = QDir::fromNativeSeparators(existingPath);
    if (path.startsWith(QLatin1String("//")))
        return path; // UNC paths: left to canonicalFilePath()
    for (int hops = 0; hops < 40; ++hops) {
        const QStringList parts = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
        // Keep the root: "/" for rooted paths; a drive ("C:") becomes "C:/".
        QString current = path.startsWith(QLatin1Char('/')) ? QStringLiteral("/") : QString();
        bool followed = false;
        for (qsizetype i = 0; i < parts.size(); ++i) {
            if (current.isEmpty())
                current = parts.at(i) + QLatin1Char('/');
            else
                current += (current.endsWith(QLatin1Char('/')) ? QString() : QStringLiteral("/"))
                    + parts.at(i);
            const QFileInfo info(current);
            QString target;
            if (info.isJunction())
                target = info.junctionTarget();
            else if (info.isSymbolicLink())
                target = info.symLinkTarget();
            if (target.isEmpty())
                continue;
            // Restart from the link's target plus whatever came after it.
            QStringList rest = parts.mid(i + 1);
            rest.prepend(QDir::fromNativeSeparators(target));
            path = QDir::cleanPath(rest.join(QLatin1Char('/')));
            followed = true;
            break;
        }
        if (!followed)
            return current.isEmpty() ? path : QDir::cleanPath(current);
    }
    return {};
}
#endif

// "pytest" or "pytest.exe" -> "pytest"; anything with a path is not a bare name.
QString bareProgramName(const QString& program)
{
    if (program.isEmpty() || program.contains(QLatin1Char('/'))
        || program.contains(QLatin1Char('\\')))
        return {};
    QString name = program;
#ifdef Q_OS_WIN
    if (name.endsWith(QLatin1String(".exe"), Qt::CaseInsensitive))
        name.chop(4);
    name = name.toLower();
#endif
    return name;
}

bool hostMatches(const QString& host, const QString& allowed)
{
    const QString h = host.toLower();
    const QString a = allowed.toLower();
    return !a.isEmpty() && (h == a || h.endsWith(QLatin1Char('.') + a));
}

} // namespace

// ------------------------------------------------------------------ Actions

QString nameOf(ActionKind kind)
{
    switch (kind) {
    case ActionKind::ReadFile:
        return QStringLiteral("read_file");
    case ActionKind::WriteFile:
        return QStringLiteral("write_file");
    case ActionKind::DeleteFile:
        return QStringLiteral("delete_file");
    case ActionKind::ListDir:
        return QStringLiteral("list_dir");
    case ActionKind::RunCommand:
        return QStringLiteral("run_command");
    case ActionKind::Git:
        return QStringLiteral("git");
    case ActionKind::Network:
        return QStringLiteral("network");
    case ActionKind::Spend:
        return QStringLiteral("spend");
    case ActionKind::ExternalMessage:
        return QStringLiteral("external_message");
    case ActionKind::CreateTeam:
        return QStringLiteral("create_team");
    case ActionKind::ChangePermissions:
        return QStringLiteral("change_permissions");
    case ActionKind::Other:
        return QStringLiteral("other");
    }
    return {};
}

QString displayName(ActionKind kind)
{
    switch (kind) {
    case ActionKind::ReadFile:
        return tr("Read a file");
    case ActionKind::WriteFile:
        return tr("Write a file");
    case ActionKind::DeleteFile:
        return tr("Delete a file");
    case ActionKind::ListDir:
        return tr("List a folder");
    case ActionKind::RunCommand:
        return tr("Run a command");
    case ActionKind::Git:
        return tr("Git");
    case ActionKind::Network:
        return tr("Network access");
    case ActionKind::Spend:
        return tr("Spend money");
    case ActionKind::ExternalMessage:
        return tr("Send a message");
    case ActionKind::CreateTeam:
        return tr("Create a team");
    case ActionKind::ChangePermissions:
        return tr("Change permissions");
    case ActionKind::Other:
        return tr("Other action");
    }
    return {};
}

QString ActionRequest::describe() const
{
    if (!summary.isEmpty())
        return summary;
    switch (kind) {
    case ActionKind::ReadFile:
    case ActionKind::WriteFile:
    case ActionKind::DeleteFile:
    case ActionKind::ListDir:
        return QStringLiteral("%1: %2").arg(displayName(kind), QDir::toNativeSeparators(path));
    case ActionKind::RunCommand:
        return QStringLiteral("%1: %2").arg(
            displayName(kind), (QStringList { program } + arguments).join(QLatin1Char(' ')));
    case ActionKind::Git:
        return QStringLiteral("git %1").arg(
            (QStringList { gitAction } + arguments).join(QLatin1Char(' ')));
    case ActionKind::Network:
        return QStringLiteral("%1: %2").arg(displayName(kind), host);
    case ActionKind::Spend:
        return QStringLiteral("%1: $%2").arg(displayName(kind)).arg(costUsd, 0, 'f', 4);
    case ActionKind::ExternalMessage:
    case ActionKind::CreateTeam:
    case ActionKind::ChangePermissions:
    case ActionKind::Other:
        return displayName(kind);
    }
    return displayName(kind);
}

// ------------------------------------------------------------------ Safety switch

SafetySwitch::SafetySwitch(QObject* parent)
    : QObject(parent)
{
}

void SafetySwitch::setPaused(bool paused)
{
    if (paused == m_paused)
        return;
    m_paused = paused;
    emit pausedChanged(paused);
}

// ------------------------------------------------------------------ Paths

QString PermissionEnforcer::resolvePath(const QString& path, const QString& baseDir)
{
    if (path.isEmpty() || path.contains(QChar(0)))
        return {};
    QString absolute = path;
    if (QDir::isRelativePath(path)) {
        if (baseDir.isEmpty() || QDir::isRelativePath(baseDir))
            return {}; // a relative path needs an absolute base
        absolute = QDir(baseDir).filePath(path);
    }
    absolute = QDir::cleanPath(absolute); // removes "." and ".." lexically

    // Resolve symlinks for the deepest part that exists, then re-attach the
    // rest (a file being created does not exist yet).
    QString existing = absolute;
    QStringList missing;
    while (!QFileInfo::exists(existing)) {
        const QFileInfo info(existing);
        const QString parent = info.absolutePath();
        if (parent == existing)
            break; // reached the root
        missing.prepend(info.fileName());
        existing = parent;
    }
#ifdef Q_OS_WIN
    // canonicalFilePath() does not reliably follow NTFS junctions, which
    // anyone can create without admin rights, so follow those (and real
    // symlinks) ourselves first.
    existing = followWindowsLinks(existing);
    if (existing.isEmpty())
        return {};
#endif
    QString resolved = QFileInfo(existing).canonicalFilePath();
    if (resolved.isEmpty())
        resolved = existing;
    for (const QString& part : std::as_const(missing))
        resolved = QDir(resolved).filePath(part);
    return QDir::cleanPath(resolved);
}

bool PermissionEnforcer::isInside(const QString& resolvedPath, const QString& resolvedRoot)
{
    if (resolvedPath.isEmpty() || resolvedRoot.isEmpty())
        return false;
    if (resolvedPath.compare(resolvedRoot, kPathCase) == 0)
        return true;
    QString root = resolvedRoot;
    if (!root.endsWith(QLatin1Char('/')))
        root += QLatin1Char('/');
    return resolvedPath.startsWith(root, kPathCase);
}

// ------------------------------------------------------------------ Enforcer

PermissionEnforcer::PermissionEnforcer(const Workspace& workspace, const SafetySwitch* safety,
    const SpendLedger* ledger, const ProviderRegistry* providers)
    : m_workspace(workspace)
    , m_safety(safety)
    , m_ledger(ledger)
    , m_providers(providers)
{
}

QString PermissionEnforcer::projectFolder(const Agent& agent) const
{
    const Room* room = m_workspace.room(agent.roomId);
    if (!room || room->kind != RoomKind::Project || room->location.kind != LocationKind::Local)
        return {};
    return room->location.path;
}

QStringList PermissionEnforcer::rootsFor(const Agent& agent) const
{
    QStringList roots;
    const QString project = projectFolder(agent);
    if (!project.isEmpty() && !QDir::isRelativePath(project))
        roots << resolvePath(project, {});
    for (const QString& p : agent.permissions.allowedPaths) {
        if (!QDir::isRelativePath(p))
            roots << resolvePath(p, {});
    }
    roots.removeAll(QString());
    return roots;
}

bool PermissionEnforcer::insideRoots(
    const Agent& agent, const QString& path, const QString& base) const
{
    const QString resolved = resolvePath(path, base);
    if (resolved.isEmpty())
        return false;
    for (const QString& root : rootsFor(agent)) {
        if (isInside(resolved, root))
            return true;
    }
    return false;
}

Decision PermissionEnforcer::check(const ActionRequest& action) const
{
    if (m_safety && m_safety->isPaused())
        return deny(tr("All agents are paused."));

    // The Thunderhead manages; it does not touch files or run commands itself.
    const bool isThunderhead = action.agentId == Workspace::thunderheadRoomId();
    switch (action.kind) {
    case ActionKind::CreateTeam:
        return ask(tr("Creating a new team always needs your approval."));
    case ActionKind::ExternalMessage:
        return ask(tr("Messages that leave this computer always need your approval."));
    case ActionKind::ChangePermissions:
        return ask(tr("Use checkProfileChange() to judge a permission change."));
    case ActionKind::Other:
        return ask(tr("This action needs your approval."));
    default:
        break;
    }
    if (isThunderhead) {
        // Its own model calls may cost money; anything paid is your decision.
        if (action.kind == ActionKind::Spend)
            return action.costUsd > 0.0 ? ask(tr("The Thunderhead wants to spend about $%1.")
                                                  .arg(action.costUsd, 0, 'f', 4))
                                        : allow();
        return deny(tr("The Thunderhead delegates work to agents; it does not act on files, "
                       "commands or the network itself."));
    }

    const Agent* agent = m_workspace.agent(action.agentId);
    if (!agent)
        return deny(tr("Unknown agent \"%1\".").arg(action.agentId));

    switch (action.kind) {
    case ActionKind::ReadFile:
    case ActionKind::WriteFile:
    case ActionKind::DeleteFile:
    case ActionKind::ListDir:
        return checkFile(*agent, action);
    case ActionKind::RunCommand:
        return checkCommand(*agent, action);
    case ActionKind::Git:
        return checkGit(*agent, action);
    case ActionKind::Network:
        return checkNetwork(*agent, action);
    case ActionKind::Spend:
        return checkSpend(*agent, action);
    default:
        break;
    }
    return deny(tr("Unsupported action."));
}

Decision PermissionEnforcer::checkFile(const Agent& agent, const ActionRequest& action) const
{
    const QString base = action.workingDir.isEmpty() ? projectFolder(agent) : action.workingDir;
    const QString resolved = resolvePath(action.path, base);
    if (resolved.isEmpty())
        return deny(tr("\"%1\" is not a usable path.").arg(action.path));
    if (insideRoots(agent, action.path, base))
        return allow();
    if (action.kind == ActionKind::DeleteFile)
        return ask(tr("%1 wants to delete %2, outside its folders.")
                       .arg(agent.name, QDir::toNativeSeparators(resolved)));
    return ask(tr("%1 wants to use %2, outside its folders.")
                   .arg(agent.name, QDir::toNativeSeparators(resolved)));
}

Decision PermissionEnforcer::checkCommand(const Agent& agent, const ActionRequest& action) const
{
    const QString name = bareProgramName(action.program);
    if (name.isEmpty())
        return ask(tr("%1 wants to run \"%2\", which is not a plain program name.")
                       .arg(agent.name, action.program));

    const QString dir = action.workingDir.isEmpty() ? projectFolder(agent) : action.workingDir;
    if (dir.isEmpty() || !insideRoots(agent, dir, {}))
        return ask(tr("%1 wants to run %2 outside its folders.").arg(agent.name, name));

    for (const QString& allowed : agent.permissions.allowedCommands) {
        if (bareProgramName(allowed) == name)
            return allow();
    }
    return ask(
        tr("%1 wants to run \"%2\", which is not on its list of commands.")
            .arg(agent.name, (QStringList { name } + action.arguments).join(QLatin1Char(' '))));
}

Decision PermissionEnforcer::checkGit(const Agent& agent, const ActionRequest& action) const
{
    if (!PermissionProfile::knownGitActions().contains(action.gitAction))
        return deny(tr("Unknown git action \"%1\".").arg(action.gitAction));

    const QString dir = action.workingDir.isEmpty() ? projectFolder(agent) : action.workingDir;
    if (dir.isEmpty() || !insideRoots(agent, dir, {}))
        return ask(tr("%1 wants to use git outside its folders.").arg(agent.name));
    if (isRemoteWrite(action.gitAction))
        return ask(tr("%1 wants to git %2. Writing to a remote always needs your approval.")
                       .arg(agent.name, action.gitAction));
    if (agent.permissions.gitActions.contains(action.gitAction))
        return allow();
    return ask(tr("%1 wants to git %2, which its permissions do not include.")
                   .arg(agent.name, action.gitAction));
}

Decision PermissionEnforcer::checkNetwork(const Agent& agent, const ActionRequest& action) const
{
    if (action.host.trimmed().isEmpty())
        return deny(tr("A network request needs a host."));
    for (const QString& allowed : agent.permissions.allowedHosts) {
        if (hostMatches(action.host, allowed))
            return allow();
    }
    return ask(tr("%1 wants to reach %2, which is not on its list of hosts.")
                   .arg(agent.name, action.host));
}

Decision PermissionEnforcer::checkSpend(const Agent& agent, const ActionRequest& action) const
{
    if (!(action.costUsd >= 0.0))
        return deny(tr("Invalid cost."));
    if (action.costUsd == 0.0)
        return allow();
    // The provider's budget, shared by every agent using it.
    if (const ProviderConfig* provider = m_providers && !action.providerId.isEmpty()
            ? m_providers->provider(action.providerId)
            : nullptr) {
        const double spent = m_ledger ? m_ledger->spentTodayByProviderUsd(provider->id) : 0.0;
        if (spent + action.costUsd > provider->dailyBudgetUsd + 1e-9)
            return ask(tr("%1 wants to spend about $%2 on %3, which has spent $%4 of its $%5 daily "
                          "budget today.")
                           .arg(agent.name)
                           .arg(action.costUsd, 0, 'f', 4)
                           .arg(provider->displayName)
                           .arg(spent, 0, 'f', 2)
                           .arg(provider->dailyBudgetUsd, 0, 'f', 2));
    }
    const double spentToday = m_ledger ? m_ledger->spentTodayUsd(agent.id) : 0.0;
    const double limit = agent.permissions.spendLimitUsd;
    if (spentToday + action.costUsd <= limit + 1e-9)
        return allow();
    return ask(tr("%1 wants to spend about $%2; it has spent $%3 of its $%4 daily limit today.")
                   .arg(agent.name)
                   .arg(action.costUsd, 0, 'f', 4)
                   .arg(spentToday, 0, 'f', 2)
                   .arg(limit, 0, 'f', 2));
}

Decision PermissionEnforcer::checkProfileChange(
    const QString& agentId, const PermissionProfile& proposed) const
{
    if (m_safety && m_safety->isPaused())
        return deny(tr("All agents are paused."));
    const Agent* agent = m_workspace.agent(agentId);
    if (!agent)
        return deny(tr("Unknown agent \"%1\".").arg(agentId));
    const PermissionProfile& current = agent->permissions;

    QStringList widened;
    const QString project = projectFolder(*agent);
    const QString resolvedProject = project.isEmpty() ? QString() : resolvePath(project, {});
    for (const QString& p : proposed.allowedPaths) {
        if (current.allowedPaths.contains(p))
            continue;
        const QString resolved = resolvePath(p, {});
        if (resolved.isEmpty() || resolvedProject.isEmpty() || !isInside(resolved, resolvedProject))
            widened << tr("folder %1").arg(QDir::toNativeSeparators(p));
    }
    for (const QString& c : proposed.allowedCommands) {
        if (!current.allowedCommands.contains(c))
            widened << tr("command %1").arg(c);
    }
    for (const QString& h : proposed.allowedHosts) {
        if (!current.allowedHosts.contains(h))
            widened << tr("host %1").arg(h);
    }
    for (const QString& g : proposed.gitActions) {
        if (!current.gitActions.contains(g))
            widened << tr("git %1").arg(g);
    }
    if (proposed.spendLimitUsd > current.spendLimitUsd)
        widened << tr("daily spend limit $%1").arg(proposed.spendLimitUsd, 0, 'f', 2);

    if (widened.isEmpty())
        return allow(tr("The change only narrows access, or stays within the project folder."));
    return ask(tr("Give %1: %2?").arg(agent->name, widened.join(QStringLiteral(", "))));
}

bool PermissionEnforcer::grant(PermissionProfile& profile, const ActionRequest& action)
{
    auto addOnce = [](QStringList& list, const QString& value) {
        if (!value.isEmpty() && !list.contains(value))
            list << value;
    };
    switch (action.kind) {
    case ActionKind::ReadFile:
    case ActionKind::WriteFile:
    case ActionKind::ListDir: {
        const QString resolved = resolvePath(action.path, action.workingDir);
        if (resolved.isEmpty())
            return false;
        // Grant the folder for files, the folder itself for listings.
        const QFileInfo info(resolved);
        addOnce(profile.allowedPaths,
            action.kind == ActionKind::ListDir || info.isDir() ? resolved : info.absolutePath());
        return true;
    }
    case ActionKind::RunCommand: {
        const QString name = bareProgramName(action.program);
        if (name.isEmpty())
            return false;
        addOnce(profile.allowedCommands, name);
        return true;
    }
    case ActionKind::Git:
        if (isRemoteWrite(action.gitAction)
            || !PermissionProfile::knownGitActions().contains(action.gitAction))
            return false;
        addOnce(profile.gitActions, action.gitAction);
        return true;
    case ActionKind::Network:
        if (action.host.trimmed().isEmpty())
            return false;
        addOnce(profile.allowedHosts, action.host.trimmed().toLower());
        return true;
    case ActionKind::DeleteFile: // deleting outside its folders is decided each time
    case ActionKind::Spend:
    case ActionKind::ExternalMessage:
    case ActionKind::CreateTeam:
    case ActionKind::ChangePermissions:
    case ActionKind::Other:
        return false;
    }
    return false;
}

bool PermissionEnforcer::applyRememberedGrant(Workspace& workspace, const ApprovalRequest& request)
{
    if (request.status != ApprovalRequest::Status::Approved || !request.rememberGrant)
        return false;
    const Agent* agent = workspace.agent(request.action.agentId);
    if (!agent)
        return false;
    Agent updated = *agent;
    ActionRequest action = request.action;
    if (action.workingDir.isEmpty()) {
        // Resolve relative paths the same way the check did.
        const Room* room = workspace.room(agent->roomId);
        if (room && room->location.kind == LocationKind::Local)
            action.workingDir = room->location.path;
    }
    if (!grant(updated.permissions, action))
        return false;
    return workspace.updateAgent(updated);
}

} // namespace thunderhead::core
