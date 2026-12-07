#include "gui/dialogs/ModelsDialog.h"

#include "core/providers/ModelCatalog.h"
#include "core/providers/ProviderHealth.h"
#include "core/providers/ProviderRegistry.h"
#include "core/spending/SpendLedger.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace thunderhead::gui {

using core::ModelInfo;

namespace {

QString priceText(double usd)
{
    return usd < 0.0 ? QString() : QString::number(usd, 'g', 6);
}

// "" or a number >= 0; anything else keeps `fallback`.
double parsePrice(const QString& text, double fallback)
{
    const QString t = text.trimmed().remove(QLatin1Char('$'));
    if (t.isEmpty())
        return -1.0;
    bool ok = false;
    const double v = t.toDouble(&ok);
    return ok && v >= 0.0 ? v : fallback;
}

QTableWidgetItem* readOnly(const QString& text)
{
    auto* item = new QTableWidgetItem(text);
    item->setFlags(item->flags() & ~Qt::ItemIsEditable);
    return item;
}

} // namespace

ModelsDialog::ModelsDialog(core::ModelCatalog* catalog, const core::ProviderRegistry* providers,
    core::ProviderHealth* health, const core::SpendLedger* ledger, QWidget* parent)
    : QDialog(parent)
    , m_catalog(catalog)
    , m_providers(providers)
    , m_health(health)
    , m_ledger(ledger)
{
    setWindowTitle(tr("Models"));
    setObjectName(QStringLiteral("modelsDialog"));
    resize(1100, 560);
    auto* layout = new QVBoxLayout(this);
    auto* intro = new QLabel(tr("What the Thunderhead chooses models by. Prices are per million "
                                "tokens, in dollars, for paid providers: they decide the spending "
                                "checks, so only you set them (empty = not set: such a model asks "
                                "you before each task). Tier and tool support help it choose; "
                                "notes are yours."),
        this);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    m_table = new QTableWidget(0, ColumnCount, this);
    m_table->setHorizontalHeaderLabels(
        { tr("Provider"), tr("Model"), tr("Tier"), tr("$ in / M"), tr("$ out / M"), tr("Context"),
            tr("Tools"), tr("Details"), tr("Track record"), tr("Notes") });
    m_table->horizontalHeader()->setSectionResizeMode(NotesColumn, QHeaderView::Stretch);
    m_table->verticalHeader()->hide();
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    layout->addWidget(m_table, 1);

    auto* buttons = new QHBoxLayout;
    auto* refresh = new QPushButton(tr("Refresh from Providers"), this);
    refresh->setObjectName(QStringLiteral("models.refresh"));
    auto* add = new QPushButton(tr("Add Model..."), this);
    auto* remove = new QPushButton(tr("Remove"), this);
    m_status = new QLabel(this);
    buttons->addWidget(refresh);
    buttons->addWidget(add);
    buttons->addWidget(remove);
    buttons->addWidget(m_status, 1);
    layout->addLayout(buttons);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    layout->addWidget(box);

    connect(refresh, &QPushButton::clicked, this, &ModelsDialog::refreshFromProviders);
    connect(add, &QPushButton::clicked, this, [this] {
        if (!m_providers)
            return;
        QStringList names;
        QStringList ids;
        for (const core::ProviderConfig& p : m_providers->providers()) {
            if (p.kind == core::ProviderKind::OpenAICompatible) {
                names << p.displayName;
                ids << p.id;
            }
        }
        bool ok = false;
        const QString name
            = QInputDialog::getItem(this, tr("Add Model"), tr("Provider:"), names, 0, false, &ok);
        if (!ok)
            return;
        const QString model = QInputDialog::getText(
            this, tr("Add Model"), tr("Model name:"), QLineEdit::Normal, QString(), &ok)
                                  .trimmed();
        if (ok && !model.isEmpty())
            addModel(ids.at(names.indexOf(name)), model);
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        const int row = m_table->currentRow();
        if (row < 0 || !m_catalog)
            return;
        applyEdits();
        m_catalog->remove(m_table->item(row, ProviderColumn)->data(Qt::UserRole).toString(),
            m_table->item(row, ModelColumn)->text());
        rebuild();
    });
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(box, &QDialogButtonBox::accepted, this, [this] {
        applyEdits();
        accept();
    });
    rebuild();
}

void ModelsDialog::rebuild()
{
    m_table->setRowCount(0);
    if (!m_catalog)
        return;
    QHash<QString, core::RunStats> stats;
    if (m_ledger) {
        for (const core::RunStats& s : m_ledger->runStatsByModel())
            stats.insert(s.providerId + QLatin1Char('\n') + s.key, s);
    }
    QList<ModelInfo> models = m_catalog->models();
    std::stable_sort(models.begin(), models.end(), [](const ModelInfo& a, const ModelInfo& b) {
        return a.providerId != b.providerId ? a.providerId < b.providerId : a.model < b.model;
    });
    m_table->setRowCount(static_cast<int>(models.size()));
    for (int r = 0; r < models.size(); ++r) {
        const ModelInfo& m = models.at(r);
        const core::ProviderConfig* p = m_providers ? m_providers->provider(m.providerId) : nullptr;
        const bool paid = p && p->billing == core::BillingKind::ApiKey;

        auto* provider = readOnly(p ? p->displayName : m.providerId);
        provider->setData(Qt::UserRole, m.providerId);
        m_table->setItem(r, ProviderColumn, provider);
        m_table->setItem(r, ModelColumn, readOnly(m.model));

        auto* tier = new QComboBox(m_table);
        tier->addItem(tr("(not rated)"), QString());
        for (const QString& t : core::modelTiers())
            tier->addItem(t, t);
        tier->setCurrentIndex(qMax(0, tier->findData(m.tier)));
        m_table->setCellWidget(r, TierColumn, tier);

        if (paid) {
            m_table->setItem(
                r, InputPriceColumn, new QTableWidgetItem(priceText(m.inputPerMTokUsd)));
            m_table->setItem(
                r, OutputPriceColumn, new QTableWidgetItem(priceText(m.outputPerMTokUsd)));
        } else {
            m_table->setItem(r, InputPriceColumn, readOnly(tr("free")));
            m_table->setItem(r, OutputPriceColumn, readOnly(tr("free")));
        }
        m_table->setItem(r, ContextColumn,
            new QTableWidgetItem(
                m.contextTokens > 0 ? QString::number(m.contextTokens) : QString()));

        auto* tools = new QComboBox(m_table);
        tools->addItem(tr("unknown"), core::nameOf(ModelInfo::Tools::Unknown));
        tools->addItem(tr("yes"), core::nameOf(ModelInfo::Tools::Yes));
        tools->addItem(tr("no"), core::nameOf(ModelInfo::Tools::No));
        tools->setCurrentIndex(qMax(0, tools->findData(core::nameOf(m.tools))));
        m_table->setCellWidget(r, ToolsColumn, tools);

        QStringList details;
        if (!m.parameterSize.isEmpty())
            details << m.parameterSize;
        if (!m.quantization.isEmpty())
            details << m.quantization;
        if (!m.installed)
            details << tr("not available now");
        auto* detailItem = readOnly(details.join(QStringLiteral(" · ")));
        if (!m.assessment.isEmpty())
            detailItem->setToolTip(tr("The Thunderhead's assessment: %1").arg(m.assessment));
        m_table->setItem(r, DetailsColumn, detailItem);

        const core::RunStats s = stats.value(m.providerId + QLatin1Char('\n') + m.model);
        QString record;
        if (s.runs > 0) {
            record = (s.runs == 1 ? tr("1 run: %2 done, %3 blocked, %4 failed")
                                  : tr("%1 runs: %2 done, %3 blocked, %4 failed").arg(s.runs))
                         .arg(s.completed)
                         .arg(s.blocked)
                         .arg(s.failed);
            if (s.costUsd > 0)
                record += tr(", $%1").arg(s.costUsd, 0, 'f', 2);
        }
        m_table->setItem(r, RecordColumn, readOnly(record));
        m_table->setItem(r, NotesColumn, new QTableWidgetItem(m.notes));
    }
    m_table->resizeColumnsToContents();
    m_table->horizontalHeader()->setSectionResizeMode(NotesColumn, QHeaderView::Stretch);
}

void ModelsDialog::applyEdits()
{
    if (!m_catalog)
        return;
    for (int r = 0; r < m_table->rowCount(); ++r) {
        const QString providerId = m_table->item(r, ProviderColumn)->data(Qt::UserRole).toString();
        const QString modelName = m_table->item(r, ModelColumn)->text();
        const ModelInfo* existing = m_catalog->model(providerId, modelName);
        if (!existing)
            continue;
        ModelInfo m = *existing;
        if (auto* tier = qobject_cast<QComboBox*>(m_table->cellWidget(r, TierColumn)))
            m.tier = tier->currentData().toString();
        if (m_table->item(r, InputPriceColumn)->flags() & Qt::ItemIsEditable) {
            m.inputPerMTokUsd
                = parsePrice(m_table->item(r, InputPriceColumn)->text(), m.inputPerMTokUsd);
            m.outputPerMTokUsd
                = parsePrice(m_table->item(r, OutputPriceColumn)->text(), m.outputPerMTokUsd);
        }
        bool ok = false;
        const int context = m_table->item(r, ContextColumn)->text().trimmed().toInt(&ok);
        m.contextTokens = ok && context > 0 ? context : 0;
        if (auto* tools = qobject_cast<QComboBox*>(m_table->cellWidget(r, ToolsColumn)))
            core::fromName(tools->currentData().toString(), &m.tools);
        m.notes = m_table->item(r, NotesColumn)->text().trimmed();
        if (!(m == *existing))
            m_catalog->set(m);
    }
}

void ModelsDialog::addModel(const QString& providerId, const QString& model)
{
    if (!m_catalog || model.trimmed().isEmpty())
        return;
    applyEdits();
    if (!m_catalog->model(providerId, model)) {
        ModelInfo info;
        info.providerId = providerId;
        info.model = model.trimmed();
        m_catalog->set(info);
    }
    rebuild();
}

void ModelsDialog::refreshFromProviders()
{
    if (!m_health || !m_providers)
        return;
    applyEdits();
    QStringList ids;
    for (const core::ProviderConfig& p : m_providers->providers()) {
        if (p.enabled && p.kind == core::ProviderKind::OpenAICompatible)
            ids << p.id;
    }
    m_status->setText(tr("Asking %n provider(s)…", nullptr, static_cast<int>(ids.size())));
    QPointer<ModelsDialog> self(this);
    m_health->checkAll(ids, true, [self](const QHash<QString, core::ProviderStatus>& results) {
        if (!self)
            return;
        QStringList problems;
        for (auto it = results.cbegin(); it != results.cend(); ++it) {
            if (!it.value().usable())
                problems << QStringLiteral("%1: %2").arg(it.key(), it.value().detail);
        }
        self->m_status->setText(
            problems.isEmpty() ? tr("Up to date.") : problems.join(QStringLiteral("  ·  ")));
        self->m_status->setToolTip(problems.join(QLatin1Char('\n')));
        self->rebuild();
    });
}

} // namespace thunderhead::gui
