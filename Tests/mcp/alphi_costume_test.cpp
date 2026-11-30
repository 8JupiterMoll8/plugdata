// Unit tests for Alphi's costumes (costume night 2026-11-29, mcp-server picture docs/research/ai-midi-face-v5/v53-roles.png),
// JUCE-free (Source/Mcp/McpAlphiCostume.h):
//  - each role has one small item, none has no item (today's robot);
//  - every item stays inside the face's 48 x 56 design px frame (his hit frame and motion repaint area), strokes included;
//  - the items use only the Alphi palette (ink, yellow, red, blue, field: docs/design/alphi-style.md), never green;
//  - the strip's one line when the role changed: "as <role>: <text>", only while it just changed, never for none.
// Build + run: scripts/test-bridge-safety.sh
#include "../../Source/Mcp/McpAlphiCostume.h"

#include <cstdio>
#include <string>

static int failures = 0;
#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
            ++failures;                                                        \
        }                                                                      \
    } while (0)

using mcp::AlphiCostumePart;
using mcp::AlphiRole;

static constexpr AlphiRole allRoles[] = { AlphiRole::CoWriter, AlphiRole::Performer, AlphiRole::Doctor, AlphiRole::Builder,
    AlphiRole::SoundDesigner };

static bool inPalette(mcp::AlphiRgba c)
{
    using P = mcp::AlphiCostumePalette;
    for (auto const& p : { P::ink, P::yellow, P::red, P::blue, P::field })
        if (c.r == p.r && c.g == p.g && c.b == p.b) return true;
    return false;
}

static void items()
{
    std::printf("items\n");
    CHECK(mcp::alphiCostume(AlphiRole::None).empty());
    for (auto r : allRoles) {
        auto const parts = mcp::alphiCostume(r);
        CHECK(!parts.empty());
        CHECK(parts.size() <= 8); // one small item, a few shapes
        for (auto const& p : parts) {
            CHECK(!p.points.empty());
            float const pad = std::max(p.strokeWidth * 0.5f, 0.0f) + (p.kind == AlphiCostumePart::Kind::Circle ? p.radius : 0.0f);
            for (auto const& pt : p.points) {
                CHECK(pt.x - pad >= 0.0f && pt.x + pad <= static_cast<float>(mcp::AlphiMetrics::w));
                CHECK(pt.y - pad >= 0.0f && pt.y + pad <= static_cast<float>(mcp::AlphiMetrics::h));
            }
            if (p.kind == AlphiCostumePart::Kind::Polygon) CHECK(p.points.size() >= 3);
            if (p.kind == AlphiCostumePart::Kind::Polyline) CHECK(p.points.size() >= 2 && p.strokeWidth > 0.0f);
            if (p.kind == AlphiCostumePart::Kind::Circle) CHECK(p.points.size() == 1 && p.radius > 0.0f);
            if (p.fill) CHECK(inPalette(*p.fill));
            if (p.strokeWidth > 0.0f) CHECK(inPalette(p.stroke));
        }
    }
    // the five items differ (a costume names its role)
    for (auto a : allRoles)
        for (auto b : allRoles)
            if (a != b) CHECK(std::string(mcp::alphiCostumeKey(a)) != std::string(mcp::alphiCostumeKey(b)));
    // the hats sit on the head's top-left, clear of the antenna stem (x 23..25); the hand items sit at the sides
    for (auto r : { AlphiRole::Builder, AlphiRole::SoundDesigner })
        for (auto const& p : mcp::alphiCostume(r))
            for (auto const& pt : p.points)
                CHECK(pt.x + std::max(p.strokeWidth * 0.5f, 0.0f) <= 23.0f);
}

static void line()
{
    std::printf("line\n");
    CHECK(mcp::alphiCostumeLine(AlphiRole::Doctor, true, "silent at the output") == "as doctor: silent at the output");
    CHECK(mcp::alphiCostumeLine(AlphiRole::SoundDesigner, true, "darker") == "as sound designer: darker");
    CHECK(mcp::alphiCostumeLine(AlphiRole::Doctor, false, "silent at the output") == "silent at the output");
    CHECK(mcp::alphiCostumeLine(AlphiRole::None, true, "x") == "x");
    CHECK(mcp::alphiCostumeLine(AlphiRole::Builder, true, "").empty()); // no text, no line
}

int main()
{
    items();
    line();
    if (failures == 0)
        std::printf("alphi_costume_test: all passed\n");
    return failures == 0 ? 0 : 1;
}
