#pragma once

#include <QWidget>

namespace thunderhead::gui {

// Stand-in content for a dock whose real widget arrives in a later milestone.
class PlaceholderPanel : public QWidget {
    Q_OBJECT
public:
    PlaceholderPanel(const QString& title, const QString& description, const QString& milestone,
        QWidget* parent = nullptr);
};

} // namespace thunderhead::gui
