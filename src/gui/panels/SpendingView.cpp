#include "gui/panels/SpendingView.h"

#include "core/model/Workspace.h"
#include "core/providers/ProviderRegistry.h"
#include "core/spending/SpendLedger.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QTableWidget>
#include <QTabWidget>
#include <QVBoxLayout>

namespace thunderhead::gui {

using core::BillingKind;
using core::UsageTotals;

namespace {

QString money(double usd)
{
    return QStringLiteral("$%1").arg(usd, 0, 'f', usd > 0 && usd < 0.01 ? 4 : 2);
}

QString count(qint64 n)
{
    return QLocale().toString(n);
}

QTableWidget* makeTable(QWidget* parent, const char* objectName, const QString& firstColumn)
{
    auto* table = new QTableWidget(0, 5, parent);
    table->setObjectName(QString::fromLatin1(objectName));
    table->setHorizontalHeaderLabels({ firstColumn, SpendingView::tr("Requests"),
        SpendingView::tr("Tokens in"), SpendingView::tr("Tokens out"), SpendingView::tr("Cost") });
    // Numbers keep their full width; the name takes what is left.
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table->verticalHeader()->hide();
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    return table;
}

void fill(QTableWidget* table, const QList<UsageTotals>& rows,
    const std::function<QString(const QString&)>& nameFor)
{
    table->setRowCount(static_cast<int>(rows.size()));
    for (int r = 0; r < rows.size(); ++r) {
        const UsageTotals& t = rows.at(r);
        const QStringList cells = { nameFor(t.key), count(t.requests), count(t.inputTokens),
            count(t.outputTokens), money(t.costUsd) };
        for (int c = 0; c < cells.size(); ++c) {
            auto* item = new QTableWidgetItem(cells.at(c));
            if (c > 0)
                item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            if (c == 0)
                item->setData(Qt::UserRole, t.key);
            table->setItem(r, c, item);
        }
    }
}

} // namespace

SpendingView::SpendingView(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("spendingView"));
    auto* layout = new QVBoxLayout(this);

    auto* top = new QHBoxLayout;
    m_periodPicker = new QComboBox(this);
    m_periodPicker->setObjectName(QStringLiteral("spending.period"));
    m_periodPicker->addItem(tr("Today"), static_cast<int>(Period::Today));
    m_periodPicker->addItem(tr("Last 7 days"), static_cast<int>(Period::Last7Days));
    m_periodPicker->addItem(tr("Last 30 days"), static_cast<int>(Period::Last30Days));
    m_periodPicker->addItem(tr("All time"), static_cast<int>(Period::AllTime));
    m_periodPicker->setCurrentIndex(2);
    connect(m_periodPicker, &QComboBox::currentIndexChanged, this, [this](int index) {
        m_period = static_cast<Period>(m_periodPicker->itemData(index).toInt());
        refresh();
    });
    m_total = new QLabel(this);
    m_total->setObjectName(QStringLiteral("spending.total"));
    QFont big = m_total->font();
    big.setPointSizeF(big.pointSizeF() * 1.4);
    big.setBold(true);
    m_total->setFont(big);
    top->addWidget(m_total);
    top->addStretch(1);
    top->addWidget(m_periodPicker);
    layout->addLayout(top);

    m_split = new QLabel(this);
    m_split->setObjectName(QStringLiteral("spending.split"));
    m_split->setWordWrap(true);
    layout->addWidget(m_split);

    m_tabs = new QTabWidget(this);
    m_byProvider = makeTable(m_tabs, "spending.byProvider", tr("Provider"));
    m_byProject = makeTable(m_tabs, "spending.byProject", tr("Project"));
    m_byAgent = makeTable(m_tabs, "spending.byAgent", tr("Agent"));
    m_tabs->addTab(m_byProvider, tr("By provider"));
    m_tabs->addTab(m_byProject, tr("By project"));
    m_tabs->addTab(m_byAgent, tr("By agent"));
    layout->addWidget(m_tabs, 1);

    refresh();
}

void SpendingView::setSources(
    core::SpendLedger* ledger, core::Workspace* workspace, const core::ProviderRegistry* providers)
{
    for (const auto& c : std::as_const(m_connections))
        disconnect(c);
    m_connections.clear();
    m_ledger = ledger;
    m_workspace = workspace;
    m_providers = providers;
    if (m_ledger)
        m_connections << connect(
            m_ledger, &core::SpendLedger::recorded, this, &SpendingView::refresh);
    if (m_workspace) // names change
        m_connections << connect(
            m_workspace, &core::Workspace::changed, this, &SpendingView::refresh);
    if (m_providers)
        m_connections << connect(
            m_providers, &core::ProviderRegistry::changed, this, &SpendingView::refresh);
    refresh();
}

void SpendingView::setPeriod(Period period)
{
    m_periodPicker->setCurrentIndex(m_periodPicker->findData(static_cast<int>(period)));
}

QDateTime SpendingView::since() const
{
    const QDateTime now = QDateTime::currentDateTimeUtc();
    switch (m_period) {
    case Period::Today:
        return core::SpendLedger::startOfTodayUtc();
    case Period::Last7Days:
        return now.addDays(-7);
    case Period::Last30Days:
        return now.addDays(-30);
    case Period::AllTime:
        return {};
    }
    return {};
}

QString SpendingView::totalText() const
{
    return m_total->text();
}

QString SpendingView::nameForAgent(const QString& id) const
{
    if (id == core::Workspace::thunderheadRoomId())
        return tr("The Thunderhead");
    if (id.isEmpty())
        return tr("(none)");
    const core::Agent* agent = m_workspace ? m_workspace->agent(id) : nullptr;
    return agent ? agent->name : tr("%1 (removed)").arg(id);
}

QString SpendingView::nameForRoom(const QString& id) const
{
    if (id.isEmpty())
        return tr("(no project)");
    const core::Room* room = m_workspace ? m_workspace->room(id) : nullptr;
    return room ? room->name : tr("%1 (removed)").arg(id);
}

void SpendingView::refresh()
{
    const bool open = m_ledger && m_ledger->isOpen();
    setEnabled(open);
    if (!open) {
        m_total->setText(tr("No spending ledger open"));
        m_split->clear();
        for (QTableWidget* t : { m_byProvider, m_byProject, m_byAgent })
            t->setRowCount(0);
        return;
    }

    const QDateTime from = since();
    const UsageTotals total = m_ledger->total(from);
    m_total->setText(tr("%1 spent").arg(money(total.costUsd)));

    // How it splits by billing: dollars only come from API keys.
    QStringList parts;
    for (const UsageTotals& b : m_ledger->byBilling(from)) {
        BillingKind kind = BillingKind::ApiKey;
        core::fromName(b.key, &kind);
        switch (kind) {
        case BillingKind::ApiKey:
            parts
                << tr("API keys: %1 over %n request(s)", nullptr, b.requests).arg(money(b.costUsd));
            break;
        case BillingKind::Subscription:
            parts << tr("Subscriptions: %n request(s), %1 tokens", nullptr, b.requests)
                         .arg(count(b.inputTokens + b.outputTokens));
            break;
        case BillingKind::Local:
            parts << tr("Local models: %n request(s), %1 tokens", nullptr, b.requests)
                         .arg(count(b.inputTokens + b.outputTokens));
            break;
        }
    }
    m_split->setText(
        parts.isEmpty() ? tr("No usage in this period.") : parts.join(QStringLiteral(" · ")));

    fill(m_byProvider, m_ledger->byProvider(from), [this](const QString& id) {
        if (!m_providers)
            return id;
        const core::ProviderConfig* p = m_providers->provider(id);
        return p ? QStringLiteral("%1 (%2)").arg(p->displayName, core::displayName(p->billing))
                 : id;
    });
    fill(
        m_byProject, m_ledger->byRoom(from), [this](const QString& id) { return nameForRoom(id); });
    fill(
        m_byAgent, m_ledger->byAgent(from), [this](const QString& id) { return nameForAgent(id); });
}

} // namespace thunderhead::gui
