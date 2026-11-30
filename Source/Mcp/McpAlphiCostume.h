/*
 // Copyright (c) 2026 PlugData MCP Team
 // For information on usage and redistribution, and for a DISCLAIMER OF ALL
 // WARRANTIES, see the file, "LICENSE.txt," in this distribution.
*/
#pragma once

// Costume night (2026-11-29; picture mcp-server docs/research/ai-midi-face-v5/v53-roles.png, style
// docs/design/alphi-style.md): the small item Alphi wears for the role the server names in /pd/alphi_say (McpAlphiSay.h).
// JUCE-free (Tests/mcp/alphi_costume_test.cpp); drawn by CanvasMcpAlphiStrip.cpp (paintAlphiCostume) on his face.
//
// One small item per role, Bauhaus shapes in ink + one primary, calm (nothing moves):
//   co-writer       a pencil at his right side (yellow body, ink tip)
//   performer       two drumsticks, one each side (ink sticks, yellow round tips)
//   doctor          a stethoscope at his right cheek (ink tube, yellow chest piece)
//   builder         a hard hat on the head's top-left (yellow dome, ink brim)
//   sound designer  a beret on the head's top-left (ink, a small stem)
//   none            nothing: today's robot
// Every item stays inside the face's 48 x 56 design px frame (his hit frame and motion repaint area): the costume never
// grows him, never moves him and never touches the dock or the click gate. Show, don't ask: the strip says the new role
// in one line ("as doctor: ..."), no approval.

#include "McpAlphi.h"
#include "McpAlphiSay.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

namespace mcp {

// The Alphi palette (alphi-style.md section 2, the widget hex): ink, the three primaries, the field.
struct AlphiCostumePalette {
    static constexpr AlphiRgba ink { 26, 26, 26, 255 };
    static constexpr AlphiRgba yellow { 247, 194, 20, 255 };
    static constexpr AlphiRgba red { 220, 41, 31, 255 };
    static constexpr AlphiRgba blue { 20, 61, 158, 255 };
    static constexpr AlphiRgba field { 247, 245, 237, 255 };
};

struct AlphiPoint {
    float x, y;
};

// One shape of an item, in design px inside the face transform (48 x 56).
struct AlphiCostumePart {
    enum class Kind { Polygon, Polyline, Circle };
    Kind kind = Kind::Polygon;
    std::vector<AlphiPoint> points; // Circle: the centre only
    float radius = 0.0f;            // Circle
    std::optional<AlphiRgba> fill;  // Polygon / Circle
    AlphiRgba stroke = AlphiCostumePalette::ink;
    float strokeWidth = 0.0f;       // 0: no stroke
};

namespace alphicostume {

using P = AlphiCostumePalette;

inline AlphiCostumePart polygon(std::vector<AlphiPoint> pts, AlphiRgba fill, float outline = 1.2f)
{
    AlphiCostumePart p;
    p.kind = AlphiCostumePart::Kind::Polygon;
    p.points = std::move(pts);
    p.fill = fill;
    p.strokeWidth = outline;
    return p;
}

inline AlphiCostumePart polyline(std::vector<AlphiPoint> pts, float width, AlphiRgba colour = P::ink)
{
    AlphiCostumePart p;
    p.kind = AlphiCostumePart::Kind::Polyline;
    p.points = std::move(pts);
    p.stroke = colour;
    p.strokeWidth = width;
    return p;
}

inline AlphiCostumePart circle(AlphiPoint c, float r, AlphiRgba fill, float outline = 1.2f)
{
    AlphiCostumePart p;
    p.kind = AlphiCostumePart::Kind::Circle;
    p.points = { c };
    p.radius = r;
    p.fill = fill;
    p.strokeWidth = outline;
    return p;
}

// Points of an ellipse arc from angle a0 to a1 (radians; y grows down, so -pi..0 is the upper half).
inline std::vector<AlphiPoint> arc(AlphiPoint c, float rx, float ry, float a0, float a1, int steps)
{
    std::vector<AlphiPoint> out;
    out.reserve(static_cast<std::size_t>(steps) + 1);
    for (int i = 0; i <= steps; ++i) {
        float const a = a0 + (a1 - a0) * static_cast<float>(i) / static_cast<float>(steps);
        out.push_back({ c.x + rx * std::cos(a), c.y + ry * std::sin(a) });
    }
    return out;
}

// A stick of half-width `hw` from a to b, as a quad.
inline std::vector<AlphiPoint> bar(AlphiPoint a, AlphiPoint b, float hw)
{
    float const dx = b.x - a.x, dy = b.y - a.y;
    float const len = std::max(std::sqrt(dx * dx + dy * dy), 0.001f);
    float const nx = -dy / len * hw, ny = dx / len * hw;
    return { { a.x + nx, a.y + ny }, { b.x + nx, b.y + ny }, { b.x - nx, b.y - ny }, { a.x - nx, a.y - ny } };
}

constexpr float pi = 3.14159265358979f;

inline std::vector<AlphiCostumePart> pencil()
{
    // Upright at his right side, the tip down: body from (46, 13) to (42, 26), the ink tip to (40.9, 29.6).
    AlphiPoint const top { 45.6f, 13.0f }, base { 42.0f, 25.6f }, tip { 41.0f, 29.4f };
    auto body = bar(top, base, 1.7f);
    std::vector<AlphiPoint> point { body[1], tip, body[2] };
    return { polygon(body, P::yellow, 1.0f), polygon(point, P::ink, 0.0f) };
}

inline std::vector<AlphiCostumePart> drumsticks()
{
    // One each side, leaning out; ink sticks with yellow round tips.
    return { polyline({ { 7.0f, 22.0f }, { 3.2f, 5.0f } }, 1.6f), circle({ 3.2f, 4.0f }, 1.8f, P::yellow, 1.0f),
        polyline({ { 41.0f, 22.0f }, { 44.8f, 5.0f } }, 1.6f), circle({ 44.8f, 4.0f }, 1.8f, P::yellow, 1.0f) };
}

inline std::vector<AlphiCostumePart> stethoscope()
{
    // From the screen's lower right corner down his right cheek to a yellow chest piece.
    return { polyline({ { 39.0f, 37.0f }, { 42.0f, 40.0f }, { 43.6f, 44.0f }, { 43.6f, 46.6f } }, 1.5f),
        circle({ 43.6f, 49.4f }, 2.8f, P::yellow, 1.2f) };
}

inline std::vector<AlphiCostumePart> hardHat()
{
    // A yellow dome on the head's top-left with an ink brim and a small ridge; clear of the antenna stem (x 23..25).
    auto dome = arc({ 13.0f, 11.0f }, 7.5f, 7.0f, -pi, 0.0f, 12);
    return { polygon(dome, P::yellow, 1.2f), polyline({ { 3.6f, 11.4f }, { 21.6f, 11.4f } }, 1.6f),
        polyline({ { 13.0f, 4.6f }, { 13.0f, 8.0f } }, 1.0f) };
}

inline std::vector<AlphiCostumePart> beret()
{
    // A flat ink beret on the head's top-left, tilted by its shape, with a small stem.
    auto top = arc({ 12.5f, 10.4f }, 9.0f, 4.6f, -pi, 0.0f, 12);
    top.push_back({ 19.0f, 11.6f });
    top.push_back({ 6.0f, 11.6f });
    return { polygon(top, P::ink, 0.0f), polyline({ { 12.5f, 5.9f }, { 14.0f, 3.8f } }, 1.4f) };
}

} // namespace alphicostume

// The item for a role (empty for none).
inline std::vector<AlphiCostumePart> alphiCostume(AlphiRole r)
{
    switch (r) {
    case AlphiRole::CoWriter: return alphicostume::pencil();
    case AlphiRole::Performer: return alphicostume::drumsticks();
    case AlphiRole::Doctor: return alphicostume::stethoscope();
    case AlphiRole::Builder: return alphicostume::hardHat();
    case AlphiRole::SoundDesigner: return alphicostume::beret();
    case AlphiRole::None:
    default: return {};
    }
}

// A short name of the drawn item (tests, the paint's repaint key).
inline char const* alphiCostumeKey(AlphiRole r)
{
    switch (r) {
    case AlphiRole::CoWriter: return "pencil";
    case AlphiRole::Performer: return "drumsticks";
    case AlphiRole::Doctor: return "stethoscope";
    case AlphiRole::Builder: return "hard-hat";
    case AlphiRole::SoundDesigner: return "beret";
    case AlphiRole::None:
    default: return "";
    }
}

// The strip's text: while the role just changed, one line names it before what he says ("as doctor: silent at the
// output"); otherwise the text as it is. No text, no line.
inline std::string alphiCostumeLine(AlphiRole r, bool justChanged, std::string const& text)
{
    if (text.empty() || !justChanged || r == AlphiRole::None) return text;
    return std::string("as ") + alphiRoleName(r) + ": " + text;
}

} // namespace mcp
