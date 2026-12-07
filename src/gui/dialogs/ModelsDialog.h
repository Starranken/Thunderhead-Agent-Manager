#pragma once

#include <QDialog>
#include <QPointer>

class QLabel;
class QTableWidget;

namespace thunderhead::core {
class ModelCatalog;
class ProviderHealth;
class ProviderRegistry;
class SpendLedger;
} // namespace thunderhead::core

namespace thunderhead::gui {

// Settings → Models: every model the app knows, per provider, with what the
// Thunderhead chooses by. You set prices (they decide spending checks), a
// tier, tool support and notes; the provider fills in size and context
// where it can; the Thunderhead's own ratings and each model's track record
// are shown. Refresh asks the providers for their current model lists.
class ModelsDialog : public QDialog {
    Q_OBJECT
public:
    enum Column {
        ProviderColumn,
        ModelColumn,
        TierColumn,
        InputPriceColumn,
        OutputPriceColumn,
        ContextColumn,
        ToolsColumn,
        DetailsColumn,
        RecordColumn,
        NotesColumn,
        ColumnCount
    };

    ModelsDialog(core::ModelCatalog* catalog, const core::ProviderRegistry* providers,
        core::ProviderHealth* health, const core::SpendLedger* ledger, QWidget* parent = nullptr);

    QTableWidget* table() const { return m_table; }
    // Writes the table's edits into the catalog (OK does this).
    void applyEdits();
    // Asks every enabled provider for its models (Refresh does this).
    void refreshFromProviders();
    void addModel(const QString& providerId, const QString& model);

private:
    void rebuild();

    QPointer<core::ModelCatalog> m_catalog;
    const core::ProviderRegistry* m_providers;
    QPointer<core::ProviderHealth> m_health;
    const core::SpendLedger* m_ledger;
    QTableWidget* m_table = nullptr;
    QLabel* m_status = nullptr;
};

} // namespace thunderhead::gui
