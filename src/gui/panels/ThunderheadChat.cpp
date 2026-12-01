#include "gui/panels/ThunderheadChat.h"

#include "core/model/Workspace.h"
#include "core/safety/ApprovalQueue.h"
#include "core/thunderhead/Thunderhead.h"
#include "core/thunderhead/ThunderheadSession.h"
#include "gui/panels/ApprovalCard.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>

namespace thunderhead::gui {

using core::ChatEntry;

namespace {

constexpr const char* kEntryName = "chat.entry";

QLabel* bubble(const QString& text, Qt::TextFormat format, const QString& style, QWidget* parent)
{
    auto* label = new QLabel(parent);
    label->setTextFormat(format);
    label->setText(text);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextBrowserInteraction);
    label->setOpenExternalLinks(true);
    label->setStyleSheet(style);
    return label;
}

} // namespace

ThunderheadChat::ThunderheadChat(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("thunderheadChat"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);

    auto* top = new QHBoxLayout;
    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("chat.status"));
    m_status->setWordWrap(true);
    m_stop = new QPushButton(tr("Stop"), this);
    m_stop->setObjectName(QStringLiteral("chat.stop"));
    m_stop->setToolTip(tr("Stop the Thunderhead. It continues the conversation when you next "
                          "write to it."));
    m_new = new QPushButton(tr("New Conversation"), this);
    m_new->setObjectName(QStringLiteral("chat.new"));
    m_new->setToolTip(tr("Forget this conversation and start a new one."));
    top->addWidget(m_status, 1);
    top->addWidget(m_stop);
    top->addWidget(m_new);
    layout->addLayout(top);

    m_scroll = new QScrollArea(this);
    m_scroll->setWidgetResizable(true);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_entries = new QWidget(m_scroll);
    m_entryLayout = new QVBoxLayout(m_entries);
    m_entryLayout->setSpacing(6);
    m_hint = new QLabel(tr("Tell the Thunderhead what you want done, for example: <i>Write and "
                           "test a small Python script in a folder of my choice.</i> It plans the "
                           "work, gives tasks to agents and reports back here. It asks you before "
                           "doing anything with real-world effects."),
        m_entries);
    m_hint->setObjectName(QStringLiteral("chat.hint"));
    m_hint->setWordWrap(true);
    m_hint->setEnabled(false);
    m_entryLayout->addWidget(m_hint);
    m_entryLayout->addStretch(1);
    m_scroll->setWidget(m_entries);
    layout->addWidget(m_scroll, 1);

    auto* bottom = new QHBoxLayout;
    m_input = new QPlainTextEdit(this);
    m_input->setObjectName(QStringLiteral("chat.input"));
    m_input->setPlaceholderText(tr("Message the Thunderhead (Enter sends, Shift+Enter: new line)"));
    m_input->setTabChangesFocus(true);
    m_input->setMaximumHeight(90);
    m_input->installEventFilter(this);
    m_send = new QPushButton(tr("Send"), this);
    m_send->setObjectName(QStringLiteral("chat.send"));
    bottom->addWidget(m_input, 1);
    bottom->addWidget(m_send, 0, Qt::AlignBottom);
    layout->addLayout(bottom);

    connect(m_send, &QPushButton::clicked, this, &ThunderheadChat::send);
    connect(m_stop, &QPushButton::clicked, this, [this] {
        if (m_thunderhead)
            m_thunderhead->session()->stop(tr("Stopped by you."));
    });
    connect(m_new, &QPushButton::clicked, this, [this] { newConversation(true); });
    setSources(nullptr, nullptr, nullptr);
}

ThunderheadChat::~ThunderheadChat()
{
    for (const auto& c : std::as_const(m_connections))
        disconnect(c);
}

void ThunderheadChat::setSources(
    core::Thunderhead* thunderhead, core::ApprovalQueue* approvals, core::Workspace* workspace)
{
    for (const auto& c : std::as_const(m_connections))
        disconnect(c);
    m_connections.clear();
    m_thunderhead = thunderhead;
    m_approvals = approvals;
    m_workspace = workspace;
    if (m_thunderhead) {
        core::ChatLog* chat = m_thunderhead->chat();
        m_connections << connect(
            chat, &core::ChatLog::appended, this, [this](const ChatEntry& entry) {
                addEntry(entry);
                scrollToEnd();
            });
        m_connections << connect(chat, &core::ChatLog::cleared, this, &ThunderheadChat::rebuild);
        m_connections << connect(m_thunderhead->session(), &core::ThunderheadSession::statusChanged,
            this, &ThunderheadChat::updateStatus);
    }
    m_input->setEnabled(m_thunderhead != nullptr);
    m_send->setEnabled(m_thunderhead != nullptr);
    m_new->setEnabled(m_thunderhead != nullptr);
    rebuild();
    updateStatus();
}

int ThunderheadChat::entryCount() const
{
    return static_cast<int>(
        m_entries->findChildren<QWidget*>(QLatin1String(kEntryName), Qt::FindDirectChildrenOnly)
            .size());
}

QString ThunderheadChat::statusText() const
{
    return m_status->text();
}

void ThunderheadChat::send()
{
    const QString text = m_input->toPlainText().trimmed();
    if (text.isEmpty() || !m_thunderhead)
        return;
    m_input->clear();
    m_thunderhead->sendUserMessage(text);
}

void ThunderheadChat::newConversation(bool confirm)
{
    if (!m_thunderhead)
        return;
    if (confirm
        && QMessageBox::question(this, tr("New Conversation"),
               tr("Start a new conversation? The Thunderhead forgets this one (the workspace, "
                  "boards and project memories stay as they are)."))
            != QMessageBox::Yes)
        return;
    m_thunderhead->session()->newConversation();
}

bool ThunderheadChat::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_input && event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)
            && !(key->modifiers() & Qt::ShiftModifier)) {
            send();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void ThunderheadChat::updateStatus()
{
    if (!m_thunderhead) {
        m_status->setText(tr("No workspace is open."));
        m_stop->setEnabled(false);
        return;
    }
    const core::ThunderheadSession* session = m_thunderhead->session();
    m_status->setText(tr("<b>Thunderhead</b> · %1").arg(session->statusText().toHtmlEscaped()));
    m_stop->setEnabled(session->isRunning());
}

void ThunderheadChat::rebuild()
{
    for (QWidget* w :
        m_entries->findChildren<QWidget*>(QLatin1String(kEntryName), Qt::FindDirectChildrenOnly)) {
        m_entryLayout->removeWidget(w);
        w->deleteLater();
        w->setObjectName(QString()); // not counted while it waits for deletion
        w->hide();
    }
    if (m_thunderhead) {
        for (const ChatEntry& entry : m_thunderhead->chat()->entries())
            addEntry(entry);
    }
    m_hint->setVisible(entryCount() == 0);
    scrollToEnd();
}

void ThunderheadChat::addEntry(const ChatEntry& entry)
{
    QWidget* widget = makeEntry(entry);
    widget->setObjectName(QLatin1String(kEntryName));
    widget->setProperty("kind", core::nameOf(entry.kind));
    m_entryLayout->insertWidget(m_entryLayout->count() - 1, widget); // before the stretch
    m_hint->hide();
    // As many as the log keeps.
    QList<QWidget*> all
        = m_entries->findChildren<QWidget*>(QLatin1String(kEntryName), Qt::FindDirectChildrenOnly);
    while (all.size() > core::ChatLog::kCap) {
        QWidget* oldest = all.takeFirst();
        m_entryLayout->removeWidget(oldest);
        oldest->setObjectName(QString());
        oldest->deleteLater();
    }
}

QWidget* ThunderheadChat::makeEntry(const ChatEntry& entry)
{
    const QString time = entry.at.toLocalTime().toString(QStringLiteral("HH:mm"));
    switch (entry.kind) {
    case ChatEntry::Kind::User: {
        auto* row = new QWidget(m_entries);
        auto* h = new QHBoxLayout(row);
        h->setContentsMargins(40, 0, 0, 0);
        h->addStretch(1);
        QLabel* label
            = bubble(entry.text.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>")),
                Qt::RichText,
                QStringLiteral("background: palette(highlight); color: palette(highlighted-text); "
                               "border-radius: 8px; padding: 6px 9px;"),
                row);
        label->setToolTip(time);
        h->addWidget(label);
        return row;
    }
    case ChatEntry::Kind::Thunderhead: {
        auto* row = new QWidget(m_entries);
        auto* h = new QHBoxLayout(row);
        h->setContentsMargins(0, 0, 40, 0);
        QLabel* label = bubble(entry.text, Qt::MarkdownText,
            QStringLiteral("background: palette(alternate-base); border-radius: 8px; "
                           "padding: 6px 9px;"),
            row);
        label->setToolTip(time);
        h->addWidget(label, 1);
        return row;
    }
    case ChatEntry::Kind::Tool:
        return bubble(QStringLiteral("⚙ ") + entry.text.toHtmlEscaped(), Qt::RichText,
            QStringLiteral("color: palette(mid); font-size: small;"), m_entries);
    case ChatEntry::Kind::Event:
        return bubble(QStringLiteral("• ") + entry.text.toHtmlEscaped(), Qt::RichText,
            QStringLiteral("color: palette(mid); font-style: italic;"), m_entries);
    case ChatEntry::Kind::Notice: {
        QLabel* label = bubble(entry.text.toHtmlEscaped(), Qt::RichText,
            QStringLiteral("color: palette(mid);"), m_entries);
        label->setAlignment(Qt::AlignHCenter);
        return label;
    }
    case ChatEntry::Kind::Error:
        return bubble(
            entry.text.toHtmlEscaped(), Qt::RichText, QStringLiteral("color: #c0392b;"), m_entries);
    case ChatEntry::Kind::Approval:
        if (m_approvals && m_approvals->request(entry.approvalId))
            return new ApprovalCard(
                m_approvals, entry.approvalId, [this](const QString& id) { return agentName(id); },
                m_entries);
        return bubble(tr("Approval request: %1 (no longer open)").arg(entry.text.toHtmlEscaped()),
            Qt::RichText, QStringLiteral("color: palette(mid);"), m_entries);
    }
    return new QLabel(entry.text, m_entries);
}

QString ThunderheadChat::agentName(const QString& agentId) const
{
    if (agentId == core::Workspace::thunderheadRoomId())
        return tr("The Thunderhead");
    const core::Agent* agent = m_workspace ? m_workspace->agent(agentId) : nullptr;
    return agent ? agent->name : agentId;
}

void ThunderheadChat::scrollToEnd()
{
    QPointer<QScrollArea> scroll = m_scroll;
    QTimer::singleShot(0, this, [scroll] {
        if (scroll)
            scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
    });
}

} // namespace thunderhead::gui
