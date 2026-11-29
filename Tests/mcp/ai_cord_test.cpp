// Unit tests for the AI cord rule (Source/Mcp/McpAiCord.h), JUCE-free (fork night B, 2026-11-29; the convention of night 3,
// docs/research/ai-wires-2026-11-28.md, picture v45): an ai.* object's LAST outlet is its AI out and its LAST inlet its AI in.
// A cord leaving an AI out is drawn in Alphi's blue (the way a Gem cord follows its gemlist outlet); the patch file is
// unchanged (a plain Pd connect).
//  - an ai.* object is one whose class or abstraction name starts with "ai." or "ai-" (the Lua alias twins), after any
//    library path ("Alphi/ai.kitchen"); "aim", "ai", "AI.x", "xai.y" are not;
//  - the last iolet only, and only when the object has iolets at all;
//  - the blue is darker on a light canvas and lighter on a dark one (it must read on both).
// Build + run: scripts/test-bridge-safety.sh
#include "../../Source/Mcp/McpAiCord.h"

#include <cstdio>

static int failures = 0;
#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
            ++failures;                                                        \
        }                                                                      \
    } while (0)

namespace {

void whoIsAnAiObject()
{
    using mcp::isAiObjectType;
    CHECK(isAiObjectType("ai.midi5"));
    CHECK(isAiObjectType("ai-midi5"));
    CHECK(isAiObjectType("ai.kitchen"));
    CHECK(isAiObjectType("ai.loop~"));
    CHECK(isAiObjectType("Alphi/ai.draw")); // a library path before the name
    CHECK(!isAiObjectType("ai"));
    CHECK(!isAiObjectType("ai."));  // a name needs something after the dot
    CHECK(!isAiObjectType("aim"));
    CHECK(!isAiObjectType("AI.x")); // Pd names are case sensitive; the widgets are lower case
    CHECK(!isAiObjectType("xai.y"));
    CHECK(!isAiObjectType(""));
    CHECK(!isAiObjectType("osc~"));
}

void lastIoletOnly()
{
    using mcp::isAiIolet;
    CHECK(isAiIolet("ai.kitchen", 0, 1)); // the kitchen's only outlet is its potion cord
    CHECK(isAiIolet("ai.midi5", 1, 2));
    CHECK(!isAiIolet("ai.midi5", 0, 2));
    CHECK(isAiIolet("ai.draw", 4, 5));
    CHECK(!isAiIolet("ai.draw", 3, 5));
    CHECK(!isAiIolet("ai.draw", 5, 5)); // out of range
    CHECK(!isAiIolet("ai.draw", -1, 5));
    CHECK(!isAiIolet("ai.draw", 0, 0));
    CHECK(!isAiIolet("lop~", 1, 2));
}

void blueOnBothCanvases()
{
    auto const light = mcp::aiCordBlue(false);
    auto const dark = mcp::aiCordBlue(true);
    CHECK(light.r == 0x14 && light.g == 0x3D && light.b == 0x9E); // aiBlue, the one blue of the style table
    CHECK(dark.b > light.b && dark.r > light.r);                // lifted on a dark canvas
    CHECK(mcp::canvasIsDark(0.2f));
    CHECK(!mcp::canvasIsDark(0.9f));
}

} // namespace

int main()
{
    whoIsAnAiObject();
    lastIoletOnly();
    blueOnBothCanvases();
    if (failures != 0) {
        std::printf("ai_cord_test: %d FAILED\n", failures);
        return 1;
    }
    std::printf("ai_cord_test: OK\n");
    return 0;
}
