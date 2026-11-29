#include "gui/panels/DebugPanel.h"

#include "core/model/Workspace.h"
#include "core/providers/ProviderRegistry.h"
#include "core/runtime/ActivityMonitor.h"
#include "core/safety/ApprovalQueue.h"
#include "core/safety/PermissionEnforcer.h"
#include "core/spending/SpendLedger.h"
#include "gui/world/WorldScene.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QRandomGenerator>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace thunderhead::gui {

using core::AgentState;
using core::TrafficKind;
using core::Workspace;

namespace {

const QList<TrafficKind> kKinds
    = { TrafficKind::Message, TrafficKind::Artifact, TrafficKind::AgentTransfer };

// Sample lines for demo mode and the "append" default.
const char* const kSampleOutput[] = {
    "Reading src/main.py",
    "Running: pytest -q",
    "3 passed, 1 failed in 0.42s",
    "Writing tests/test_cli.py",
    "Asking the Thunderhead for clarification",
    "Waiting for approval: git push",
    "Summarising findings",
};

int randomIndex(qsizetype size)
{
    return size <= 0 ? -1 : QRandomGenerator::global()->bounded(static_cast<int>(size));
}

void reselect(QComboBox* box, const QVariant& data)
{
    const int index = box->findData(data);
    box->setCurrentIndex(index >= 0 ? index : (box->count() > 0 ? 0 : -1));
}

} // namespace

DebugPanel::DebugPanel(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("debugPanel"));
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    outer->addWidget(scroll);
    auto* body = new QWidget(scroll);
    scroll->setWidget(body);
    auto* layout = new QVBoxLayout(body);

    // ---- Agent
    auto* agentBox = new QGroupBox(tr("Agent"), body);
    auto* agentLayout = new QVBoxLayout(agentBox);
    m_agent = new QComboBox(agentBox);
    m_agent->setObjectName(QStringLiteral("debug.agent"));
    agentLayout->addWidget(m_agent);

    auto* states = new QGridLayout;
    const QList<AgentState>& all = core::allAgentStates();
    for (int i = 0; i < all.size(); ++i) {
        auto* button = new QPushButton(core::displayName(all.at(i)), agentBox);
        button->setObjectName(QStringLiteral("debug.state.") + core::nameOf(all.at(i)));
        connect(button, &QPushButton::clicked, this, [this, i] { setState(currentAgentId(), i); });
        states->addWidget(button, i / 2, i % 2);
    }
    agentLayout->addLayout(states);

    auto* moveRow = new QHBoxLayout;
    m_room = new QComboBox(agentBox);
    auto* moveButton = new QPushButton(tr("Move"), agentBox);
    connect(moveButton, &QPushButton::clicked, this,
        [this] { moveAgent(currentAgentId(), m_room->currentData().toString()); });
    moveRow->addWidget(m_room, 1);
    moveRow->addWidget(moveButton);
    agentLayout->addLayout(moveRow);

    auto* outputRow = new QHBoxLayout;
    m_output = new QLineEdit(agentBox);
    m_output->setPlaceholderText(tr("Output line"));
    auto* outputButton = new QPushButton(tr("Append"), agentBox);
    auto appendNow = [this] {
        const QString text = m_output->text().isEmpty()
            ? QString::fromLatin1(kSampleOutput[randomIndex(std::size(kSampleOutput))])
            : m_output->text();
        appendOutput(currentAgentId(), text);
        m_output->clear();
    };
    connect(outputButton, &QPushButton::clicked, this, appendNow);
    connect(m_output, &QLineEdit::returnPressed, this, appendNow);
    outputRow->addWidget(m_output, 1);
    outputRow->addWidget(outputButton);
    agentLayout->addLayout(outputRow);

    auto* addRow = new QHBoxLayout;
    m_role = new QComboBox(agentBox);
    auto* addButton = new QPushButton(tr("Add Agent"), agentBox);
    connect(addButton, &QPushButton::clicked, this, [this] {
        const QString id = addAgent(m_role->currentData().toString());
        reselect(m_agent, id);
    });
    addRow->addWidget(m_role, 1);
    addRow->addWidget(addButton);
    agentLayout->addLayout(addRow);
    layout->addWidget(agentBox);

    // ---- Hallways
    auto* hallBox = new QGroupBox(tr("Hallway traffic"), body);
    auto* hallLayout = new QFormLayout(hallBox);
    m_hallway = new QComboBox(hallBox);
    m_direction = new QComboBox(hallBox);
    m_direction->addItem(tr("A → B"), true);
    m_direction->addItem(tr("B → A"), false);
    m_kind = new QComboBox(hallBox);
    for (TrafficKind kind : kKinds)
        m_kind->addItem(core::displayName(kind));
    auto* sendButton = new QPushButton(tr("Send Packet"), hallBox);
    connect(sendButton, &QPushButton::clicked, this, [this] {
        sendPacket(m_hallway->currentData().toString(), m_direction->currentData().toBool(),
            m_kind->currentIndex());
    });
    hallLayout->addRow(tr("Hallway:"), m_hallway);
    hallLayout->addRow(tr("Direction:"), m_direction);
    hallLayout->addRow(tr("Kind:"), m_kind);
    hallLayout->addRow(sendButton);
    m_ambient = new QCheckBox(tr("Ambient traffic"), hallBox);
    m_ambient->setChecked(true);
    connect(m_ambient, &QCheckBox::toggled, this, [this](bool on) {
        if (m_scene)
            m_scene->setAmbientTraffic(on);
    });
    hallLayout->addRow(m_ambient);
    layout->addWidget(hallBox);

    // ---- Safety
    auto* safetyBox = new QGroupBox(tr("Approvals and spending"), body);
    auto* safetyLayout = new QFormLayout(safetyBox);
    m_approvalSample = new QComboBox(safetyBox);
    m_approvalSample->addItems({ tr("Run an unlisted command"), tr("git push"),
        tr("Write outside its folder"), tr("Spend $0.25"), tr("Create a new team") });
    auto* askButton = new QPushButton(tr("Request Approval"), safetyBox);
    askButton->setObjectName(QStringLiteral("debug.requestApproval"));
    connect(askButton, &QPushButton::clicked, this,
        [this] { requestApproval(currentAgentId(), m_approvalSample->currentIndex()); });
    auto* usageButton = new QPushButton(tr("Record a Model Call"), safetyBox);
    usageButton->setObjectName(QStringLiteral("debug.recordUsage"));
    connect(usageButton, &QPushButton::clicked, this, [this] { recordUsage(currentAgentId()); });
    safetyLayout->addRow(tr("Request:"), m_approvalSample);
    safetyLayout->addRow(askButton);
    safetyLayout->addRow(usageButton);
    layout->addWidget(safetyBox);

    // ---- Demo
    m_demo = new QCheckBox(tr("Demo mode (random activity)"), body);
    m_demo->setObjectName(QStringLiteral("debug.demo"));
    connect(m_demo, &QCheckBox::toggled, this, &DebugPanel::setDemoRunning);
    layout->addWidget(m_demo);
    layout->addStretch(1);

    m_demoTimer.setInterval(1200);
    connect(&m_demoTimer, &QTimer::timeout, this, &DebugPanel::demoStep);
}

void DebugPanel::setSources(
    core::Workspace* workspace, core::ActivityMonitor* monitor, WorldScene* scene)
{
    for (const auto& c : std::as_const(m_connections))
        disconnect(c);
    m_connections.clear();
    m_workspace = workspace;
    m_monitor = monitor;
    m_scene = scene;
    if (m_workspace)
        m_connections << connect(m_workspace, &Workspace::changed, this, &DebugPanel::rebuildLists);
    if (m_scene)
        m_scene->setAmbientTraffic(m_ambient->isChecked());
    rebuildLists();
    setEnabled(m_workspace != nullptr);
}

void DebugPanel::setSafetySources(core::ApprovalQueue* approvals, core::SpendLedger* ledger,
    const core::ProviderRegistry* providers)
{
    disconnect(m_decidedConnection);
    m_myRequests.clear();
    m_approvals = approvals;
    m_ledger = ledger;
    m_providers = providers;
    if (m_approvals) {
        // Once a faked request is decided, its agent stops waiting.
        m_decidedConnection
            = connect(m_approvals, &core::ApprovalQueue::decided, this, [this](const QString& id) {
                  const QString agentId = m_myRequests.take(id);
                  if (!agentId.isEmpty() && m_monitor)
                      m_monitor->setState(agentId, AgentState::Idle);
              });
    }
}

QString DebugPanel::requestApproval(const QString& agentId, int which)
{
    if (!m_approvals || !m_workspace || agentId.isEmpty())
        return {};
    core::ActionRequest action;
    action.agentId = agentId;
    switch (which) {
    case 0:
        action.kind = core::ActionKind::RunCommand;
        action.program = QStringLiteral("pip");
        action.arguments = { QStringLiteral("install"), QStringLiteral("requests") };
        break;
    case 1:
        action.kind = core::ActionKind::Git;
        action.gitAction = QStringLiteral("push");
        action.arguments = { QStringLiteral("origin"), QStringLiteral("main") };
        break;
    case 2:
        action.kind = core::ActionKind::WriteFile;
        action.path = QDir::home().filePath(QStringLiteral("Documents/notes.txt"));
        break;
    case 3:
        action.kind = core::ActionKind::Spend;
        action.costUsd = 0.25;
        break;
    case 4:
        action.kind = core::ActionKind::CreateTeam;
        action.summary = tr("Create a team \"Docs\" to write the README");
        break;
    default:
        return {};
    }
    // Ask the real enforcer for the reason, as runtimes will.
    const core::PermissionEnforcer enforcer(*m_workspace, nullptr, m_ledger);
    const core::Decision decision = enforcer.check(action);
    const QString reason
        = decision.reason.isEmpty() ? tr("Requested from the debug panel.") : decision.reason;
    if (m_monitor)
        m_monitor->setState(agentId, AgentState::WaitingApproval, action.describe());
    const QString id = m_approvals->submit(action, reason);
    m_myRequests.insert(id, agentId);
    return id;
}

bool DebugPanel::recordUsage(const QString& agentId)
{
    if (!m_ledger || !m_workspace)
        return false;
    core::UsageRecord usage;
    usage.agentId = agentId;
    if (const core::Agent* agent = m_workspace->agent(agentId)) {
        usage.providerId = agent->provider.providerId;
        usage.model = agent->provider.model;
        usage.roomId = agent->roomId;
    } else if (agentId == Workspace::thunderheadRoomId()) {
        usage.providerId = QStringLiteral("claude-code");
    }
    if (usage.providerId.isEmpty())
        usage.providerId = QStringLiteral("ollama");
    const core::ProviderConfig* provider
        = m_providers ? m_providers->provider(usage.providerId) : nullptr;
    usage.billing = provider ? provider->billing : core::BillingKind::Local;
    usage.inputTokens = QRandomGenerator::global()->bounded(500, 6000);
    usage.outputTokens = QRandomGenerator::global()->bounded(100, 2000);
    // Only API-key providers cost money: a plausible price, $3 / $15 per million tokens.
    if (usage.billing == core::BillingKind::ApiKey)
        usage.costUsd = (usage.inputTokens * 3.0 + usage.outputTokens * 15.0) / 1'000'000.0;
    usage.note = tr("Recorded from the debug panel");
    return m_ledger->record(usage);
}

QString DebugPanel::currentAgentId() const
{
    return m_agent->currentData().toString();
}

void DebugPanel::rebuildLists()
{
    const QVariant agent = m_agent->currentData();
    const QVariant room = m_room->currentData();
    const QVariant hallway = m_hallway->currentData();
    const QVariant role = m_role->currentData();
    const QSignalBlocker b1(m_agent), b2(m_room), b3(m_hallway), b4(m_role);
    m_agent->clear();
    m_room->clear();
    m_hallway->clear();
    m_role->clear();
    if (m_workspace) {
        // The Thunderhead first: its state can be set like an agent's.
        m_agent->addItem(tr("Thunderhead"), Workspace::thunderheadRoomId());
        for (const core::Agent& a : m_workspace->agents())
            m_agent->addItem(a.name, a.id);
        for (const core::Room& r : m_workspace->rooms())
            m_room->addItem(r.name, r.id);
        for (const core::Hallway& h : m_workspace->hallways()) {
            const core::Room* a = m_workspace->room(h.roomA);
            const core::Room* b = m_workspace->room(h.roomB);
            m_hallway->addItem(
                tr("%1 ↔ %2").arg(a ? a->name : h.roomA, b ? b->name : h.roomB), h.id);
        }
        for (const core::Role& r : m_workspace->roles())
            m_role->addItem(r.name, r.id);
    }
    reselect(m_agent, agent);
    reselect(m_room, room);
    reselect(m_hallway, hallway);
    reselect(m_role, role);
}

// ------------------------------------------------------------------ Actions

void DebugPanel::setState(const QString& agentId, int stateIndex)
{
    const QList<AgentState>& all = core::allAgentStates();
    if (!m_monitor || agentId.isEmpty() || stateIndex < 0 || stateIndex >= all.size())
        return;
    const AgentState state = all.at(stateIndex);
    m_monitor->setState(agentId, state, tr("Set from the debug panel"));
}

void DebugPanel::moveAgent(const QString& agentId, const QString& roomId)
{
    const core::Agent* agent = m_workspace ? m_workspace->agent(agentId) : nullptr;
    if (!agent || roomId.isEmpty() || agent->roomId == roomId)
        return;
    core::Agent moved = *agent;
    moved.roomId = roomId;
    m_workspace->updateAgent(moved);
}

void DebugPanel::sendPacket(const QString& hallwayId, bool fromRoomA, int kindIndex)
{
    const core::Hallway* hallway = m_workspace ? m_workspace->hallway(hallwayId) : nullptr;
    if (!hallway || !m_monitor || kindIndex < 0 || kindIndex >= kKinds.size())
        return;
    m_monitor->reportTraffic(
        hallwayId, fromRoomA ? hallway->roomA : hallway->roomB, kKinds.at(kindIndex));
}

void DebugPanel::appendOutput(const QString& agentId, const QString& text)
{
    if (m_monitor && !agentId.isEmpty() && !text.isEmpty())
        m_monitor->appendOutput(agentId, text);
}

QString DebugPanel::addAgent(const QString& roleId)
{
    if (!m_workspace || !m_workspace->role(roleId))
        return {};
    core::Agent agent;
    agent.name = tr("Agent %1").arg(m_workspace->agents().size() + 1);
    agent.roleId = roleId;
    agent.provider = { QStringLiteral("ollama"), QString() };
    if (!m_workspace->addAgent(agent))
        return {};
    return agent.id;
}

void DebugPanel::setDemoRunning(bool running)
{
    if (running)
        m_demoTimer.start();
    else
        m_demoTimer.stop();
    const QSignalBlocker blocker(m_demo);
    m_demo->setChecked(running);
}

void DebugPanel::demoStep()
{
    if (!m_workspace || !m_monitor || m_workspace->agents().isEmpty())
        return;
    const QList<core::Agent>& agents = m_workspace->agents();
    const core::Agent& agent = agents.at(randomIndex(agents.size()));
    const int roll = QRandomGenerator::global()->bounded(100);

    if (roll < 45) {
        // Mostly the busy states; rarely the attention-grabbing ones.
        static const QList<AgentState> common
            = { AgentState::Idle, AgentState::Thinking, AgentState::Working, AgentState::Working,
                  AgentState::Communicating, AgentState::Queued };
        const AgentState state = roll < 3 ? AgentState::Error
            : roll < 6                    ? AgentState::WaitingApproval
                                          : common.at(randomIndex(common.size()));
        m_monitor->setState(agent.id, state, tr("Demo"));
    } else if (roll < 70) {
        m_monitor->appendOutput(
            agent.id, QString::fromLatin1(kSampleOutput[randomIndex(std::size(kSampleOutput))]));
    } else if (roll < 92) {
        const QList<core::Hallway>& halls = m_workspace->hallways();
        if (!halls.isEmpty()) {
            const core::Hallway& h = halls.at(randomIndex(halls.size()));
            const int kind = QRandomGenerator::global()->bounded(2); // messages and artifacts
            m_monitor->reportTraffic(h.id, roll % 2 ? h.roomA : h.roomB, kKinds.at(kind));
        }
    } else {
        // Occasionally an agent wanders to another room (this changes the model).
        const QList<core::Room>& rooms = m_workspace->rooms();
        const core::Room& room = rooms.at(randomIndex(rooms.size()));
        moveAgent(agent.id, room.id);
    }
}

} // namespace thunderhead::gui
