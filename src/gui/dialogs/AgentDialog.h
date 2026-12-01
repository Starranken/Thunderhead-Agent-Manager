#pragma once

#include "core/model/Entities.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLineEdit;
class QPlainTextEdit;

namespace thunderhead::core {
class ProviderRegistry;
class Workspace;
} // namespace thunderhead::core

namespace thunderhead::gui {

// Create or edit an agent: name, role, provider and model, skills, and its
// permission profile. Edits by the user are applied directly: the user is
// the authority the Thunderhead's requests are checked against.
class AgentDialog : public QDialog {
    Q_OBJECT
public:
    AgentDialog(const core::Workspace& workspace, const core::ProviderRegistry& providers,
        const core::Agent& agent, bool isNew, QWidget* parent = nullptr);

    // The agent as edited (valid after accept()).
    core::Agent agent() const;

    // Text fields <-> lists, public for tests.
    static QStringList splitList(const QString& text); // commas or new lines
    static QString joinList(const QStringList& list);

private:
    core::Agent m_agent;
    QLineEdit* m_name = nullptr;
    QComboBox* m_role = nullptr;
    QComboBox* m_provider = nullptr;
    QComboBox* m_model = nullptr;
    QLineEdit* m_skills = nullptr;
    QLineEdit* m_commands = nullptr;
    QList<QCheckBox*> m_git;
    QPlainTextEdit* m_paths = nullptr;
    QLineEdit* m_hosts = nullptr;
    QDoubleSpinBox* m_spend = nullptr;
};

} // namespace thunderhead::gui
