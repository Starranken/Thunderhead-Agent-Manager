#include "gui/world/ThunderheadSprite.h"

#include "gui/world/PixelArt.h"

#include <QCursor>
#include <QGraphicsSceneMouseEvent>
#include <QPainter>

namespace thunderhead::gui {

using namespace pixel;
using core::AgentState;

namespace {

const QColor kCloud { 0xe6, 0xe9, 0xff };
const QColor kCloudShade { 0xa9, 0xaf, 0xd6 };
const QColor kStormCloud { 0x8a, 0x8f, 0xab };
const QColor kEye { 0x1a, 0x1a, 0x24 };
const QColor kBolt { 0xff, 0xd2, 0x3f };
const QColor kConsole { 0x22, 0x1f, 0x33 };
const QColor kConsoleGlow { 0x5c, 0xe1, 0xe6 };
const QColor kAlertRed { 0xe8, 0x4a, 0x4a };

} // namespace

ThunderheadSprite::ThunderheadSprite(QGraphicsItem* parent)
    : QGraphicsObject(parent)
{
    setZValue(5);
    setCursor(Qt::PointingHandCursor);
    setToolTip(tr("The Thunderhead"));
}

void ThunderheadSprite::setActivityState(AgentState state)
{
    if (state == m_state)
        return;
    m_state = state;
    update();
}

void ThunderheadSprite::advance(int ms)
{
    m_elapsedMs += ms;
    update();
}

QRectF ThunderheadSprite::boundingRect() const
{
    return QRectF(-34, -52, 68, 76);
}

void ThunderheadSprite::paint(QPainter* painter, const QStyleOptionGraphicsItem*, QWidget*)
{
    painter->setRenderHint(QPainter::Antialiasing, false);
    auto px = [painter](qreal x, qreal y, qreal w, qreal h, const QColor& c) {
        painter->fillRect(QRectF(x, y, w, h), c);
    };

    // Console on the floor, with a slowly pulsing screen.
    px(-18, 10, 36, 10, kConsole);
    px(-20, 18, 40, 4, kConsole.darker(130));
    QColor glow = kConsoleGlow;
    glow.setAlpha(140 + static_cast<int>((m_elapsedMs / 250) % 4) * 25);
    px(-14, 12, 28, 4, glow);

    // The cloud bobs gently (2 px, twice a second), more urgently on alerts.
    const bool alert = m_state == AgentState::WaitingApproval || m_state == AgentState::Error;
    const int bobPeriod = alert ? 250 : 500;
    const qreal y0 = -30 + ((m_elapsedMs / bobPeriod) % 2) * 2;
    const QColor body = m_state == AgentState::Error ? kStormCloud : kCloud;
    const QColor shade = m_state == AgentState::Error ? kStormCloud.darker(130) : kCloudShade;

    // Lightning under the cloud while it thinks, works or talks.
    const bool busy = m_state == AgentState::Thinking || m_state == AgentState::Working
        || m_state == AgentState::Communicating;
    if (busy && (m_elapsedMs / 120) % 5 != 0) {
        const qreal side = ((m_elapsedMs / 600) % 2) ? 8 : -12;
        px(side, y0 + 18, 4, 4, kBolt);
        px(side - 3, y0 + 22, 4, 4, kBolt);
        px(side, y0 + 26, 3, 5, kBolt);
    }

    // Cloud: a base and three bumps, with a shaded underside.
    px(-28, y0 + 6, 56, 12, body);
    px(-20, y0 - 2, 18, 10, body);
    px(-4, y0 - 8, 20, 16, body);
    px(14, y0, 12, 8, body);
    px(-28, y0 + 16, 56, 2, shade);
    px(-30, y0 + 8, 2, 8, body);
    px(28, y0 + 8, 2, 8, body);

    // Eyes, blinking every three seconds.
    const bool blink = (m_elapsedMs % 3000) < 150;
    if (blink) {
        px(-10, y0 + 9, 6, 1, kEye);
        px(5, y0 + 9, 6, 1, kEye);
    } else {
        px(-10, y0 + 7, 6, 5, kEye);
        px(5, y0 + 7, 6, 5, kEye);
        px(-8, y0 + 8, 2, 2, kCloud); // highlights
        px(7, y0 + 8, 2, 2, kCloud);
    }

    // Status marks above the cloud.
    if (m_state == AgentState::WaitingApproval && (m_elapsedMs / 300) % 2 == 0) {
        px(-2, y0 - 22, 5, 9, kBolt);
        px(-2, y0 - 11, 5, 3, kBolt);
    } else if (m_state == AgentState::Error) {
        for (int i = 0; i < 7; ++i) {
            px(-4 + i, y0 - 20 + i, 2, 2, kAlertRed);
            px(2 - i, y0 - 20 + i, 2, 2, kAlertRed);
        }
    } else if (m_state == AgentState::Queued) {
        px(-3, y0 - 18, 7, 2, kCloudShade);
        px(-3, y0 - 10, 7, 2, kCloudShade);
        px(-1, y0 - 16, 3, 6, kCloudShade);
    }

    painter->setFont(labelFont(6, true));
    painter->setPen(palette::hubWall);
    painter->drawText(
        QRectF(-34, 21, 68, 8), Qt::AlignHCenter | Qt::AlignTop, core::displayName(m_state));
}

void ThunderheadSprite::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
    event->accept(); // don't start dragging the room
}

void ThunderheadSprite::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
    if (event->button() == Qt::LeftButton)
        emit clicked();
}

} // namespace thunderhead::gui
