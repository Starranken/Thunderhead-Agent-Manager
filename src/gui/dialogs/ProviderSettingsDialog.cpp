#include "gui/dialogs/ProviderSettingsDialog.h"

#include "core/providers/OpenAICompatibleProvider.h"
#include "core/providers/ProviderHealth.h"
#include "core/runtime/ClaudeCodeRun.h"
#include "core/secrets/SecretStore.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

namespace thunderhead::gui {

using core::BillingKind;
using core::ProviderConfig;
using core::ProviderKind;

namespace {

// Runs a secret-store call to completion. The stores answer asynchronously
// (and may show an unlock prompt), so a local event loop waits for them.
template <typename Start> bool waitFor(Start start, QString* error)
{
    QEventLoop loop;
    bool ok = false;
    bool finished = false;
    start([&](bool success, const QString& message) {
        ok = success;
        if (error)
            *error = message;
        finished = true;
        loop.quit();
    });
    if (!finished) // a store that answered at once must not leave us waiting
        loop.exec();
    return ok;
}

} // namespace

ProviderSettingsDialog::ProviderSettingsDialog(core::ProviderRegistry* registry,
    core::SecretStore* secrets, const QString& savePath, QWidget* parent)
    : QDialog(parent)
    , m_registry(registry)
    , m_secrets(secrets)
    , m_savePath(savePath)
{
    setObjectName(QStringLiteral("providerSettings"));
    setWindowTitle(tr("Providers"));
    resize(860, 420);
    auto* layout = new QVBoxLayout(this);

    layout->addWidget(new QLabel(tr("The AI services your agents can use. Subscriptions are used "
                                    "through their official CLI; API keys are stored in your "
                                    "system's credential store, never in files."),
        this));

    m_table = new QTableWidget(0, 8, this);
    m_table->setHorizontalHeaderLabels({ tr("Name"), tr("Type"), tr("Billing"), tr("Address"),
        tr("Default model"), tr("At once"), tr("API key"), tr("Daily budget") });
    m_table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    m_table->verticalHeader()->hide();
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    connect(m_table, &QTableWidget::itemSelectionChanged, this, &ProviderSettingsDialog::refresh);
    connect(m_table, &QTableWidget::cellDoubleClicked, this, &ProviderSettingsDialog::editProvider);
    layout->addWidget(m_table, 1);

    auto* buttons = new QHBoxLayout;
    auto* add = new QPushButton(tr("Add..."), this);
    m_editButton = new QPushButton(tr("Edit..."), this);
    m_removeButton = new QPushButton(tr("Remove"), this);
    m_keyButton = new QPushButton(tr("Set API Key..."), this);
    m_removeKeyButton = new QPushButton(tr("Remove API Key"), this);
    m_testButton = new QPushButton(tr("Test Connection"), this);
    m_testButton->setObjectName(QStringLiteral("providers.test"));
    connect(m_testButton, &QPushButton::clicked, this, [this] {
        bool ok = false;
        const QString message = testConnection(selectedId(), &ok);
        if (ok)
            QMessageBox::information(this, tr("Test Connection"), message);
        else
            QMessageBox::warning(this, tr("Test Connection"), message);
    });
    connect(add, &QPushButton::clicked, this, &ProviderSettingsDialog::addProvider);
    connect(m_editButton, &QPushButton::clicked, this, &ProviderSettingsDialog::editProvider);
    connect(m_removeButton, &QPushButton::clicked, this, &ProviderSettingsDialog::removeProvider);
    connect(m_keyButton, &QPushButton::clicked, this, &ProviderSettingsDialog::setKeyInteractive);
    connect(m_removeKeyButton, &QPushButton::clicked, this,
        &ProviderSettingsDialog::removeKeyInteractive);
    for (QPushButton* b :
        { add, m_editButton, m_removeButton, m_keyButton, m_removeKeyButton, m_testButton })
        buttons->addWidget(b);
    buttons->addStretch(1);
    layout->addLayout(buttons);

    m_storeLabel = new QLabel(this);
    m_storeLabel->setEnabled(false);
    layout->addWidget(m_storeLabel);

    auto* close = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(close, &QDialogButtonBox::rejected, this, &QDialog::accept);
    layout->addWidget(close);

    connect(m_registry, &core::ProviderRegistry::changed, this, &ProviderSettingsDialog::refresh);
    refresh();
}

QString ProviderSettingsDialog::selectedId() const
{
    const QList<QTableWidgetItem*> items = m_table->selectedItems();
    return items.isEmpty() ? QString()
                           : m_table->item(items.first()->row(), 0)->data(Qt::UserRole).toString();
}

void ProviderSettingsDialog::refresh()
{
    const QString keep = selectedId();
    {
        const QSignalBlocker blocker(m_table);
        const QList<ProviderConfig>& list = m_registry->providers();
        m_table->setRowCount(static_cast<int>(list.size()));
        for (int r = 0; r < list.size(); ++r) {
            const ProviderConfig& p = list.at(r);
            const QString key = !p.needsApiKey() ? tr("not needed")
                : p.hasStoredKey                 ? tr("saved")
                                                 : tr("not set");
            const QStringList cells = { p.displayName + (p.enabled ? QString() : tr(" (off)")),
                core::displayName(p.kind), core::displayName(p.billing),
                p.kind == ProviderKind::ClaudeCode ? tr("(CLI)") : p.baseUrl,
                p.defaultModel.isEmpty() ? tr("(provider default)") : p.defaultModel,
                QString::number(p.maxConcurrent), key,
                p.needsApiKey() ? QStringLiteral("$%1").arg(p.dailyBudgetUsd, 0, 'f', 2)
                                : tr("free") };
            for (int c = 0; c < cells.size(); ++c)
                m_table->setItem(r, c, new QTableWidgetItem(cells.at(c)));
            m_table->item(r, 0)->setData(Qt::UserRole, p.id);
            if (p.id == keep)
                m_table->selectRow(r);
        }
    }
    const ProviderConfig* selected = m_registry->provider(selectedId());
    m_editButton->setEnabled(selected);
    m_removeButton->setEnabled(selected);
    m_testButton->setEnabled(selected);
    const bool keyed = selected && selected->needsApiKey() && m_secrets && m_secrets->isAvailable();
    m_keyButton->setEnabled(keyed);
    m_removeKeyButton->setEnabled(keyed && selected->hasStoredKey);
    m_storeLabel->setText(m_secrets && m_secrets->isAvailable()
            ? tr("Keys are stored in: %1").arg(m_secrets->backendName())
            : tr("No secure credential store is available, so API keys cannot be saved."));
}

bool ProviderSettingsDialog::persist()
{
    QString error;
    if (m_savePath.isEmpty() || m_registry->save(m_savePath, &error))
        return true;
    // Only interrupt the user when the dialog is on screen; a hidden dialog
    // (or a test) must never block on a message box.
    if (isVisible())
        QMessageBox::warning(this, tr("Providers"), error);
    qWarning("Could not save providers: %s", qPrintable(error));
    return false;
}

void ProviderSettingsDialog::setKeyFlag(const QString& providerId, bool hasKey)
{
    if (const ProviderConfig* p = m_registry->provider(providerId);
        p && p->hasStoredKey != hasKey) {
        ProviderConfig updated = *p;
        updated.hasStoredKey = hasKey;
        m_registry->update(updated);
        persist();
    }
}

bool ProviderSettingsDialog::saveApiKey(const QString& providerId, const QString& key)
{
    const ProviderConfig* p = m_registry->provider(providerId);
    if (!p || !m_secrets || !m_secrets->isAvailable() || key.trimmed().isEmpty())
        return false;
    const QString entry = p->secretKey();
    QString error;
    const bool ok
        = waitFor([&](auto done) { m_secrets->writeSecret(entry, key.trimmed(), done); }, &error);
    if (ok)
        setKeyFlag(providerId, true);
    else if (isVisible())
        QMessageBox::warning(this, tr("API Key"), tr("The key could not be saved: %1").arg(error));
    return ok;
}

QString ProviderSettingsDialog::testConnection(const QString& providerId, bool* ok)
{
    *ok = false;
    const ProviderConfig* p = m_registry->provider(providerId);
    if (!p)
        return tr("Choose a provider first.");

    if (p->kind == ProviderKind::ClaudeCode) {
        QString program, error;
        QStringList args;
        if (!core::ClaudeCodeRun::resolveCommand(
                p->baseUrl, { QStringLiteral("--version") }, &program, &args, &error))
            return error;
        QProcess process;
        process.start(program, args);
        process.closeWriteChannel(); // nothing to read: never wait for input
        if (!process.waitForFinished(20000)) {
            process.kill();
            return tr("Claude Code did not answer within 20 seconds.");
        }
        const QString out = QString::fromUtf8(process.readAllStandardOutput()).trimmed();
        if (process.exitCode() != 0)
            return tr("Claude Code failed: %1")
                .arg(QString::fromUtf8(process.readAllStandardError()).trimmed());
        *ok = true;
        return tr("Found Claude Code %1.\nAgents use your signed-in account (run \"claude\" once "
                  "in a terminal "
                  "to sign in if you have not).")
            .arg(out);
    }

    if (p->kind != ProviderKind::OpenAICompatible)
        return tr("Testing %1 providers arrives with their support after v1.")
            .arg(core::displayName(p->kind));

    // With the saved key, read from the keychain just for this check.
    core::OpenAICompatibleProvider probe(*p);
    probe.setKeyLoader(core::ProviderHealth::keyLoaderFrom(m_secrets, p->secretKey()));
    QEventLoop loop;
    QStringList models;
    QString error;
    bool answered = false;
    bool keyProblem = false;
    probe.fetchModels(15000, [&](const core::OpenAICompatibleProvider::ModelsReply& r) {
        models = r.models;
        error = r.error;
        keyProblem = r.keyMissing || r.httpStatus == 401 || r.httpStatus == 403;
        answered = true;
        loop.quit();
    });
    QTimer::singleShot(15000, &loop, &QEventLoop::quit);
    if (!answered)
        loop.exec();
    if (!answered)
        return tr("%1 did not answer within 15 seconds. Is it running?").arg(p->displayName);
    if (keyProblem)
        return tr("%1\n\nCheck the API key (Set API Key).").arg(error);
    if (!error.isEmpty())
        return tr("%1\n\nIs the server running at %2?").arg(error, p->baseUrl);
    *ok = true;
    QString message
        = tr("%1 is running and offers %n model(s):", nullptr, static_cast<int>(models.size()))
              .arg(p->displayName);
    message += QLatin1Char('\n') + models.mid(0, 15).join(QLatin1Char('\n'));
    if (!p->defaultModel.isEmpty() && !models.contains(p->defaultModel)
        && p->id != QLatin1String("polystrata"))
        message
            += tr("\n\nThe default model \"%1\" is not among them; pull it, or pick one of these.")
                   .arg(p->defaultModel);
    return message;
}

bool ProviderSettingsDialog::removeApiKey(const QString& providerId)
{
    const ProviderConfig* p = m_registry->provider(providerId);
    if (!p || !m_secrets)
        return false;
    const QString entry = p->secretKey();
    QString error;
    const bool ok = waitFor([&](auto done) { m_secrets->deleteSecret(entry, done); }, &error);
    if (ok)
        setKeyFlag(providerId, false);
    else if (isVisible())
        QMessageBox::warning(
            this, tr("API Key"), tr("The key could not be removed: %1").arg(error));
    return ok;
}

void ProviderSettingsDialog::setKeyInteractive()
{
    const ProviderConfig* p = m_registry->provider(selectedId());
    if (!p)
        return;
    bool ok = false;
    const QString key = QInputDialog::getText(this, tr("API Key for %1").arg(p->displayName),
        tr("Paste the API key. It is stored in %1 and not shown again.")
            .arg(m_secrets ? m_secrets->backendName() : QString()),
        QLineEdit::Password, QString(), &ok);
    if (ok && !key.trimmed().isEmpty())
        saveApiKey(p->id, key);
}

void ProviderSettingsDialog::removeKeyInteractive()
{
    const ProviderConfig* p = m_registry->provider(selectedId());
    if (!p)
        return;
    if (QMessageBox::question(
            this, tr("Remove API Key"), tr("Remove the saved API key for %1?").arg(p->displayName))
        == QMessageBox::Yes)
        removeApiKey(p->id);
}

bool ProviderSettingsDialog::editForm(ProviderConfig& config, bool isNew)
{
    QDialog form(this);
    form.setWindowTitle(isNew ? tr("Add Provider") : tr("Edit Provider"));
    auto* layout = new QFormLayout(&form);

    // Ready-made settings for known services.
    QComboBox* preset = nullptr;
    const QList<ProviderConfig> presets = core::ProviderRegistry::presets();
    if (isNew) {
        preset = new QComboBox(&form);
        preset->setObjectName(QStringLiteral("provider.preset"));
        preset->addItem(tr("Custom"), QString());
        for (const ProviderConfig& p : presets)
            preset->addItem(p.displayName, p.id);
        layout->addRow(tr("Preset:"), preset);
    }

    auto* id = new QLineEdit(config.id, &form);
    id->setEnabled(isNew); // agents refer to the id
    auto* name = new QLineEdit(config.displayName, &form);
    auto* kind = new QComboBox(&form);
    for (ProviderKind k : { ProviderKind::OpenAICompatible, ProviderKind::ClaudeCode,
             ProviderKind::AnthropicApi, ProviderKind::GeminiApi })
        kind->addItem(core::displayName(k), static_cast<int>(k));
    kind->setCurrentIndex(kind->findData(static_cast<int>(config.kind)));
    auto* billing = new QComboBox(&form);
    for (BillingKind b : { BillingKind::Local, BillingKind::ApiKey, BillingKind::Subscription })
        billing->addItem(core::displayName(b), static_cast<int>(b));
    billing->setCurrentIndex(billing->findData(static_cast<int>(config.billing)));
    auto* url = new QLineEdit(config.baseUrl, &form);
    url->setPlaceholderText(QStringLiteral("http://127.0.0.1:11434/v1"));
    url->setToolTip(
        tr("For servers: the API address, ending in /v1.\nFor Claude Code: the path to the claude "
           "program, or empty to find it on PATH."));
    auto* model = new QLineEdit(config.defaultModel, &form);
    auto* concurrent = new QSpinBox(&form);
    concurrent->setRange(1, 64);
    concurrent->setValue(config.maxConcurrent);
    auto* enabled = new QCheckBox(tr("Agents may use this provider"), &form);
    enabled->setChecked(config.enabled);
    auto* budget = new QDoubleSpinBox(&form);
    budget->setObjectName(QStringLiteral("provider.budget"));
    budget->setRange(0.0, 100000.0);
    budget->setDecimals(2);
    budget->setPrefix(QStringLiteral("$"));
    budget->setValue(config.dailyBudgetUsd);
    budget->setToolTip(tr("What agents may spend through this provider per day without asking "
                          "you. $0: every paid call asks."));
    auto syncBudget = [billing, budget] {
        budget->setEnabled(
            static_cast<BillingKind>(billing->currentData().toInt()) == BillingKind::ApiKey);
    };
    syncBudget();
    connect(billing, &QComboBox::currentIndexChanged, &form, syncBudget);
    if (preset) {
        connect(preset, &QComboBox::currentIndexChanged, &form, [=](int index) {
            const QString chosen = preset->itemData(index).toString();
            for (const ProviderConfig& p : presets) {
                if (p.id != chosen)
                    continue;
                id->setText(p.id);
                name->setText(p.displayName);
                kind->setCurrentIndex(kind->findData(static_cast<int>(p.kind)));
                billing->setCurrentIndex(billing->findData(static_cast<int>(p.billing)));
                url->setText(p.baseUrl);
                model->setText(p.defaultModel);
                concurrent->setValue(p.maxConcurrent);
            }
        });
    }

    layout->addRow(tr("Id:"), id);
    layout->addRow(tr("Name:"), name);
    layout->addRow(tr("Type:"), kind);
    layout->addRow(tr("Billing:"), billing);
    layout->addRow(tr("Address:"), url);
    layout->addRow(tr("Default model:"), model);
    layout->addRow(tr("Requests at once:"), concurrent);
    layout->addRow(tr("Daily budget:"), budget);
    layout->addRow(enabled);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &form);
    layout->addRow(box);
    connect(box, &QDialogButtonBox::rejected, &form, &QDialog::reject);
    connect(box, &QDialogButtonBox::accepted, &form, [&] {
        ProviderConfig candidate = config;
        candidate.id = id->text().trimmed();
        candidate.displayName = name->text().trimmed();
        candidate.kind = static_cast<ProviderKind>(kind->currentData().toInt());
        candidate.billing = static_cast<BillingKind>(billing->currentData().toInt());
        candidate.baseUrl = url->text().trimmed();
        candidate.defaultModel = model->text().trimmed();
        candidate.maxConcurrent = concurrent->value();
        candidate.enabled = enabled->isChecked();
        candidate.dailyBudgetUsd = candidate.billing == BillingKind::ApiKey ? budget->value() : 0.0;
        if (const QString problem = m_registry->validate(candidate, isNew); !problem.isEmpty()) {
            QMessageBox::warning(&form, form.windowTitle(), problem);
            return;
        }
        config = candidate;
        form.accept();
    });
    return form.exec() == QDialog::Accepted;
}

void ProviderSettingsDialog::addProvider()
{
    ProviderConfig config;
    config.billing = BillingKind::ApiKey;
    config.maxConcurrent = 4;
    if (!editForm(config, true))
        return;
    QString error;
    if (!m_registry->add(config, &error))
        QMessageBox::warning(this, tr("Add Provider"), error);
    else
        persist();
}

void ProviderSettingsDialog::editProvider()
{
    const ProviderConfig* p = m_registry->provider(selectedId());
    if (!p)
        return;
    ProviderConfig config = *p;
    if (!editForm(config, false))
        return;
    QString error;
    if (!m_registry->update(config, &error))
        QMessageBox::warning(this, tr("Edit Provider"), error);
    else
        persist();
}

void ProviderSettingsDialog::removeProvider()
{
    const ProviderConfig* p = m_registry->provider(selectedId());
    if (!p)
        return;
    const QString id = p->id;
    if (QMessageBox::question(this, tr("Remove Provider"),
            tr("Remove %1? Agents that use it will need another provider.").arg(p->displayName))
        != QMessageBox::Yes)
        return;
    if (p->hasStoredKey)
        removeApiKey(id); // don't leave its key behind in the credential store
    m_registry->remove(id);
    persist();
}

} // namespace thunderhead::gui
