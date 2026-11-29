#include "gui/world/PixelArt.h"

#include <QImage>

#include <map>

namespace thunderhead::gui::pixel {

using core::AgentState;

const QPixmap& Animation::frameAt(qint64 elapsedMs) const
{
    Q_ASSERT(!frames.isEmpty());
    const qint64 index = (elapsedMs * framesPerSecond / 1000) % frames.size();
    return frames.at(static_cast<qsizetype>(index));
}

QColor roleColor(const QString& roleId)
{
    if (roleId == QLatin1String("coder"))
        return { 0x4f, 0x8c, 0xff };
    if (roleId == QLatin1String("tester"))
        return { 0x4c, 0xc2, 0x6b };
    if (roleId == QLatin1String("reviewer"))
        return { 0xb0, 0x6c, 0xf0 };
    if (roleId == QLatin1String("researcher"))
        return { 0xf2, 0x9a, 0x3e };
    // Other roles: a stable hue from the id.
    return QColor::fromHsv(static_cast<int>(qHash(roleId) % 360), 150, 230);
}

QColor trafficColor(core::TrafficKind kind)
{
    switch (kind) {
    case core::TrafficKind::Message:
        return palette::message;
    case core::TrafficKind::Artifact:
        return palette::artifact;
    case core::TrafficKind::AgentTransfer:
        return palette::agentTransfer;
    }
    return palette::message;
}

QFont labelFont(int pixelSize, bool bold)
{
    QFont font(QStringLiteral("monospace"));
    font.setStyleHint(QFont::Monospace, QFont::NoAntialias);
    font.setPixelSize(pixelSize);
    font.setBold(bold);
    return font;
}

namespace {

const QColor kOutline { 0x10, 0x10, 0x18 };
const QColor kSkin { 0xf1, 0xc2, 0x9a };
const QColor kEyes { 0x1a, 0x1a, 0x24 };
const QColor kLegs { 0x2b, 0x2e, 0x44 };
const QColor kBubble { 0xf4, 0xf4, 0xf8 };
const QColor kIconDark { 0x30, 0x30, 0x40 };
const QColor kAlert { 0xff, 0xd2, 0x3f };
const QColor kErrorRed { 0xe8, 0x4a, 0x4a };
const QColor kSpark { 0xff, 0xf3, 0x8a };

// Character rows are offset by 8 so the 8 rows above stay free for bubbles.
constexpr int kTop = 8;

class Canvas {
public:
    Canvas()
        : m_image(kSpriteWidth, kSpriteHeight, QImage::Format_ARGB32_Premultiplied)
    {
        m_image.fill(Qt::transparent);
    }

    void px(int x, int y, const QColor& c)
    {
        if (x >= 0 && y >= 0 && x < kSpriteWidth && y < kSpriteHeight)
            m_image.setPixelColor(x, y, c);
    }
    void rect(int x, int y, int w, int h, const QColor& c)
    {
        for (int j = y; j < y + h; ++j)
            for (int i = x; i < x + w; ++i)
                px(i, j, c);
    }
    QPixmap pixmap() const { return QPixmap::fromImage(m_image); }

private:
    QImage m_image;
};

struct Pose {
    int bob = 0; // whole body offset down, 0 or 1
    int leftLegLift = 0; // 0 or 1
    int rightLegLift = 0;
    int leftArmUp = 0; // 0..2
    int rightArmUp = 0;
    bool grey = false; // error tint
};

QColor tint(const QColor& c, bool grey)
{
    if (!grey)
        return c;
    const int v = qGray(c.rgb());
    return QColor(v, v, v);
}

void drawCharacter(Canvas& c, const QColor& body, const Pose& pose)
{
    const int y0 = kTop + pose.bob;
    const QColor skin = tint(kSkin, pose.grey);
    const QColor shirt = tint(body, pose.grey);
    const QColor shirtDark = tint(body.darker(140), pose.grey);
    const QColor legs = tint(kLegs, pose.grey);

    // Head (rows 1-5) with outline.
    c.rect(5, y0 + 0, 6, 1, kOutline);
    c.rect(4, y0 + 1, 1, 5, kOutline);
    c.rect(11, y0 + 1, 1, 5, kOutline);
    c.rect(5, y0 + 1, 6, 5, skin);
    c.rect(5, y0 + 1, 6, 1, shirtDark); // hair
    c.px(6, y0 + 3, kEyes);
    c.px(9, y0 + 3, kEyes);

    // Body (rows 6-10).
    c.rect(4, y0 + 6, 8, 1, kOutline);
    c.rect(4, y0 + 7, 8, 4, shirt);
    c.rect(4, y0 + 10, 8, 1, shirtDark);

    // Arms: columns 3 and 12, raised by up to 2 px.
    c.rect(3, y0 + 7 - pose.leftArmUp, 1, 3, shirtDark);
    c.px(3, y0 + 10 - pose.leftArmUp, skin);
    c.rect(12, y0 + 7 - pose.rightArmUp, 1, 3, shirtDark);
    c.px(12, y0 + 10 - pose.rightArmUp, skin);

    // Legs (rows 11-14) and feet (row 15). Lifting a leg shortens it.
    const int legTop = y0 + 11;
    const int left = 3 - pose.leftLegLift - pose.bob;
    const int right = 3 - pose.rightLegLift - pose.bob;
    c.rect(5, legTop, 2, left, legs);
    c.rect(9, legTop, 2, right, legs);
    c.rect(5, legTop + left, 2, 1, kOutline);
    c.rect(9, legTop + right, 2, 1, kOutline);
}

// A 10 x 7 speech bubble at the top centre, with a tail.
void drawBubble(Canvas& c)
{
    c.rect(3, 0, 10, 1, kOutline);
    c.rect(2, 1, 1, 5, kOutline);
    c.rect(13, 1, 1, 5, kOutline);
    c.rect(3, 6, 10, 1, kOutline);
    c.rect(3, 1, 10, 5, kBubble);
    c.px(7, 7, kOutline);
}

QList<QPixmap> buildFrames(AgentState state, const QColor& body, int* fps)
{
    QList<QPixmap> frames;
    auto frame = [&](const Pose& pose, auto&& extra) {
        Canvas c;
        drawCharacter(c, body, pose);
        extra(c);
        frames << c.pixmap();
    };
    auto nothing = [](Canvas&) {};

    switch (state) {
    case AgentState::Idle:
        *fps = 2;
        frame(Pose {}, nothing);
        frame(Pose { .bob = 1 }, nothing);
        break;

    case AgentState::Walking:
        *fps = 8;
        frame(Pose { .leftLegLift = 1, .rightArmUp = 1 }, nothing);
        frame(Pose { .bob = 1 }, nothing);
        frame(Pose { .rightLegLift = 1, .leftArmUp = 1 }, nothing);
        frame(Pose { .bob = 1 }, nothing);
        break;

    case AgentState::Thinking:
        *fps = 3;
        for (int dots = 1; dots <= 3; ++dots) {
            frame(Pose { .rightArmUp = 2 }, [dots](Canvas& c) {
                drawBubble(c);
                for (int i = 0; i < dots; ++i)
                    c.rect(4 + i * 3, 3, 2, 1, kIconDark);
            });
        }
        break;

    case AgentState::Working:
        *fps = 6;
        frame(Pose { .leftArmUp = 2 }, [](Canvas& c) { c.px(3, 5, kSpark); });
        frame(Pose { .rightArmUp = 2 }, [](Canvas& c) { c.px(12, 5, kSpark); });
        frame(Pose { .leftArmUp = 1, .rightArmUp = 2 }, [](Canvas& c) {
            c.px(11, 4, kSpark);
            c.px(13, 6, kSpark);
        });
        frame(Pose { .leftArmUp = 2, .rightArmUp = 1 }, [](Canvas& c) {
            c.px(2, 6, kSpark);
            c.px(4, 4, kSpark);
        });
        break;

    case AgentState::Communicating:
        *fps = 3;
        frame(Pose { .rightArmUp = 1 }, [](Canvas& c) {
            drawBubble(c);
            c.rect(4, 2, 8, 1, kIconDark);
            c.rect(4, 4, 5, 1, kIconDark);
        });
        frame(Pose { .leftArmUp = 1 }, [](Canvas& c) {
            drawBubble(c);
            c.rect(4, 2, 5, 1, kIconDark);
            c.rect(4, 4, 8, 1, kIconDark);
        });
        break;

    case AgentState::Queued:
        // An hourglass whose sand runs down.
        *fps = 2;
        for (int sand = 0; sand < 3; ++sand) {
            frame(Pose {}, [sand](Canvas& c) {
                c.rect(5, 0, 6, 1, kIconDark);
                c.rect(5, 7, 6, 1, kIconDark);
                c.rect(6, 1, 4, 1, kIconDark);
                c.rect(7, 2, 2, 1, kIconDark);
                c.rect(7, 5, 2, 1, kIconDark);
                c.rect(6, 6, 4, 1, kIconDark);
                c.rect(7, 3, 2, 2, kIconDark);
                // Sand: shrinking on top, growing at the bottom.
                if (sand < 2)
                    c.rect(7, 1, 2, 1, kAlert);
                if (sand >= 1)
                    c.rect(7, 6, 2, 1, kAlert);
                if (sand == 2)
                    c.rect(6, 6, 4, 1, kAlert);
            });
        }
        break;

    case AgentState::WaitingApproval:
        // A blinking "!" — it should catch the eye.
        *fps = 3;
        frame(Pose { .leftArmUp = 2, .rightArmUp = 2 }, [](Canvas& c) {
            c.rect(6, 0, 4, 8, kOutline);
            c.rect(7, 0, 2, 5, kAlert);
            c.rect(7, 6, 2, 1, kAlert);
        });
        frame(Pose {}, nothing);
        break;

    case AgentState::Error:
        *fps = 2;
        frame(Pose { .grey = true }, [](Canvas& c) {
            for (int i = 0; i < 5; ++i) {
                c.px(5 + i, 1 + i, kErrorRed);
                c.px(9 - i, 1 + i, kErrorRed);
            }
        });
        frame(Pose { .bob = 1, .grey = true }, [](Canvas& c) {
            for (int i = 0; i < 5; ++i) {
                c.px(5 + i, 2 + i, kErrorRed);
                c.px(9 - i, 2 + i, kErrorRed);
            }
        });
        break;
    }
    return frames;
}

} // namespace

const Animation& agentAnimation(AgentState state, const QColor& bodyColor)
{
    // std::map: references to its values stay valid as the cache grows.
    static std::map<QString, Animation> cache;
    const QString key = core::nameOf(state) + QLatin1Char('/') + bodyColor.name();
    auto it = cache.find(key);
    if (it == cache.end()) {
        Animation animation;
        animation.frames = buildFrames(state, bodyColor, &animation.framesPerSecond);
        it = cache.emplace(key, std::move(animation)).first;
    }
    return it->second;
}

} // namespace thunderhead::gui::pixel
