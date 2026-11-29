#include "gui/dialogs/AgentDialog.h"

#include "core/model/Workspace.h"
#include "core/providers/ProviderRegistry.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QVBoxLayout>

namespace thunderhead::gui {

QStringList AgentDialog::splitList(const QString& text)
{
    static const QRegularExpression separators(QStringLiteral("[,\\n]"));
    QStringList result;
    for (const QString& part : text.split(separators)) {
        const QString trimmed = part.trimmed();
        if (!trimmed.isEmpty() && !result.contains(trimmed))
            result << trimmed;
    }
    return result;
}

QString AgentDialog::joinList(const QStringList& list)
{
    return list.join(QStringLiteral(", "));
}

AgentDialog::AgentDialog(const core::Workspace& workspace, const core::ProviderRegistry& providers,
    const core::Agent& agent, bool isNew, QWidget* parent)
    : QDialog(parent)
    , m_agent(agent)
{
    setObjectName(QStringLiteral("agentDialog"));
    setWindowTitle(isNew ? tr("New Agent") : tr("Edit %1").arg(agent.name));
    auto* layout = new QVBoxLayout(this);

    auto* who = new QFormLayout;
    m_name = new QLineEdit(agent.name, this);
    m_role = new QComboBox(this);
    for (const core::Role& role : workspace.roles())
        m_role->addItem(role.name, role.id);
    m_role->setCurrentIndex(qMax(0, m_role->findData(agent.roleId)));

    m_provider = new QComboBox(this);
    for (const core::ProviderConfig& p : providers.providers())
        m_provider->addItem(
            QStringLiteral("%1 (%2)").arg(p.displayName, core::displayName(p.billing)), p.id);
    if (m_provider->findData(agent.provider.providerId) < 0 && !agent.provider.providerId.isEmpty())
        m_provider->addItem(
            tr("%1 (not set up)").arg(agent.provider.providerId), agent.provider.providerId);
    m_provider->setCurrentIndex(qMax(0, m_provider->findData(agent.provider.providerId)));

    m_model = new QComboBox(this);
    m_model->setEditable(true);
    m_model->setToolTip(
        tr("The model name the provider uses, e.g. qwen2.5-coder:14b for Ollama. Empty uses "
           "the provider's default. Settings → Providers → Test Connection lists what a "
           "server has."));
    m_model->lineEdit()->setPlaceholderText(tr("provider default"));
    const core::ProviderRegistry* registry = &providers; // outlives the dialog
    auto fillModels = [this, registry] {
        const QString keep = m_model->currentText();
        m_model->clear();
        if (const core::ProviderConfig* p
            = registry->provider(m_provider->currentData().toString());
            p && !p->defaultModel.isEmpty())
            m_model->addItem(p->defaultModel);
        m_model->setCurrentText(keep);
    };
    m_model->setCurrentText(agent.provider.model);
    fillModels();
    m_model->setCurrentText(agent.provider.model);
    connect(m_provider, &QComboBox::currentIndexChanged, this, fillModels);

    m_skills = new QLineEdit(joinList(agent.skillTags), this);
    m_skills->setPlaceholderText(tr("e.g. python, testing"));
    who->addRow(tr("Name:"), m_name);
    who->addRow(tr("Role:"), m_role);
    who->addRow(tr("Provider:"), m_provider);
    who->addRow(tr("Model:"), m_model);
    who->addRow(tr("Skills:"), m_skills);
    layout->addLayout(who);

    auto* perms = new QGroupBox(tr("Permissions (anything else asks you first)"), this);
    auto* form = new QFormLayout(perms);
    m_commands = new QLineEdit(joinList(agent.permissions.allowedCommands), perms);
    m_commands->setPlaceholderText(tr("e.g. python, pytest"));
    form->addRow(tr("Commands:"), m_commands);

    auto* gitBox = new QWidget(perms);
    auto* gitGrid = new QGridLayout(gitBox);
    gitGrid->setContentsMargins(0, 0, 0, 0);
    const QStringList actions = core::PermissionProfile::knownGitActions();
    for (int i = 0; i < actions.size(); ++i) {
        auto* box = new QCheckBox(actions.at(i), gitBox);
        box->setChecked(agent.permissions.gitActions.contains(actions.at(i)));
        if (actions.at(i) == QLatin1String("push"))
            box->setToolTip(tr("Pushing always asks you first, even when ticked."));
        gitGrid->addWidget(box, i / 4, i % 4);
        m_git << box;
    }
    form->addRow(tr("Git:"), gitBox);

    m_paths = new QPlainTextEdit(agent.permissions.allowedPaths.join(QLatin1Char('\n')), perms);
    m_paths->setPlaceholderText(
        tr("Extra folders, one per line. The project folder is always included."));
    m_paths->setMaximumHeight(70);
    form->addRow(tr("Folders:"), m_paths);
    m_hosts = new QLineEdit(joinList(agent.permissions.allowedHosts), perms);
    m_hosts->setPlaceholderText(tr("e.g. pypi.org"));
    form->addRow(tr("Web hosts:"), m_hosts);
    m_spend = new QDoubleSpinBox(perms);
    m_spend->setPrefix(QStringLiteral("$"));
    m_spend->setRange(0, 10000);
    m_spend->setDecimals(2);
    m_spend->setValue(agent.permissions.spendLimitUsd);
    m_spend->setToolTip(
        tr("Paid usage allowed per day without asking. $0 means every paid call asks."));
    form->addRow(tr("Daily spend:"), m_spend);
    layout->addWidget(perms);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        if (m_name->text().trimmed().isEmpty()) {
            QMessageBox::warning(this, windowTitle(), tr("An agent needs a name."));
            return;
        }
        accept();
    });
    layout->addWidget(buttons);
}

core::Agent AgentDialog::agent() const
{
    core::Agent a = m_agent;
    a.name = m_name->text().trimmed();
    a.roleId = m_role->currentData().toString();
    a.provider = { m_provider->currentData().toString(), m_model->currentText().trimmed() };
    a.skillTags = splitList(m_skills->text());
    a.permissions.allowedCommands = splitList(m_commands->text());
    a.permissions.gitActions.clear();
    for (QCheckBox* box : m_git) {
        if (box->isChecked())
            a.permissions.gitActions << box->text();
    }
    a.permissions.allowedPaths = splitList(m_paths->toPlainText());
    a.permissions.allowedHosts = splitList(m_hosts->text());
    a.permissions.spendLimitUsd = m_spend->value();
    return a;
}

} // namespace thunderhead::gui
