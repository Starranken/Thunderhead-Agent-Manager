#include "gui/PlaceholderPanel.h"

#include <QLabel>
#include <QVBoxLayout>

namespace thunderhead::gui {

PlaceholderPanel::PlaceholderPanel(
    const QString& title, const QString& description, const QString& milestone, QWidget* parent)
    : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);

    auto* heading = new QLabel(QStringLiteral("<b>%1</b>").arg(title.toHtmlEscaped()), this);
    auto* body = new QLabel(description, this);
    body->setWordWrap(true);
    auto* badge = new QLabel(tr("Planned for %1").arg(milestone), this);
    badge->setEnabled(false); // rendered greyed out

    layout->addWidget(heading);
    layout->addWidget(body);
    layout->addWidget(badge);
    layout->addStretch(1);
}

} // namespace thunderhead::gui
