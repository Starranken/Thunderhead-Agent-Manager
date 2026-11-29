#pragma once

#include <QDateTime>
#include <QPointer>
#include <QWidget>

class QComboBox;
class QLabel;
class QTableWidget;
class QTabWidget;

namespace thunderhead::core {
class ProviderRegistry;
class SpendLedger;
class Workspace;
} // namespace thunderhead::core

namespace thunderhead::gui {

// Central spending: the total for a period, split by how each provider is
// paid (API dollars, subscription usage, local use), with tables per
// provider, per project and per agent.
class SpendingView : public QWidget {
    Q_OBJECT
public:
    enum class Period { Today, Last7Days, Last30Days, AllTime };

    explicit SpendingView(QWidget* parent = nullptr);

    void setSources(core::SpendLedger* ledger, core::Workspace* workspace,
        const core::ProviderRegistry* providers);
    void setPeriod(Period period);
    void refresh();

    // The tables, for tests: rows are sorted by cost, most expensive first.
    QTableWidget* providerTable() const { return m_byProvider; }
    QTableWidget* projectTable() const { return m_byProject; }
    QTableWidget* agentTable() const { return m_byAgent; }
    QString totalText() const;

private:
    QDateTime since() const;
    QString nameForAgent(const QString& id) const;
    QString nameForRoom(const QString& id) const;

    QPointer<core::SpendLedger> m_ledger;
    QPointer<core::Workspace> m_workspace;
    QPointer<const core::ProviderRegistry> m_providers;
    QList<QMetaObject::Connection> m_connections;
    Period m_period = Period::Last30Days;

    QComboBox* m_periodPicker = nullptr;
    QLabel* m_total = nullptr;
    QLabel* m_split = nullptr;
    QTabWidget* m_tabs = nullptr;
    QTableWidget* m_byProvider = nullptr;
    QTableWidget* m_byProject = nullptr;
    QTableWidget* m_byAgent = nullptr;
};

} // namespace thunderhead::gui
