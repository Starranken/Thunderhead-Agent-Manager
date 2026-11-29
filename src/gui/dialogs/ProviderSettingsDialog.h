#pragma once

#include "core/providers/ProviderRegistry.h"

#include <QDialog>

class QLabel;
class QPushButton;
class QTableWidget;

namespace thunderhead::core {
class SecretStore;
}

namespace thunderhead::gui {

// Settings → Providers: the AI services agents can use. Add, edit and remove
// providers, and save or remove their API keys in the OS credential store.
// Keys are typed into a password field and go straight to the store; this
// dialog never shows a saved key.
class ProviderSettingsDialog : public QDialog {
    Q_OBJECT
public:
    ProviderSettingsDialog(core::ProviderRegistry* registry, core::SecretStore* secrets,
        const QString& savePath, QWidget* parent = nullptr);

    // Non-interactive versions of the buttons, used by tests.
    bool saveApiKey(const QString& providerId, const QString& key);
    bool removeApiKey(const QString& providerId);
    // Checks the provider answers: lists its models, or runs `claude --version`.
    // Returns a message for people; *ok tells whether it worked.
    QString testConnection(const QString& providerId, bool* ok);

    QTableWidget* table() const { return m_table; }

private:
    void refresh();
    QString selectedId() const;
    void addProvider();
    void editProvider();
    void removeProvider();
    void setKeyInteractive();
    void removeKeyInteractive();
    bool persist();
    void setKeyFlag(const QString& providerId, bool hasKey);
    // Shows the form; returns false if cancelled.
    bool editForm(core::ProviderConfig& config, bool isNew);

    core::ProviderRegistry* m_registry;
    core::SecretStore* m_secrets;
    QString m_savePath;

    QTableWidget* m_table = nullptr;
    QPushButton* m_editButton = nullptr;
    QPushButton* m_removeButton = nullptr;
    QPushButton* m_keyButton = nullptr;
    QPushButton* m_removeKeyButton = nullptr;
    QPushButton* m_testButton = nullptr;
    QLabel* m_storeLabel = nullptr;
};

} // namespace thunderhead::gui
