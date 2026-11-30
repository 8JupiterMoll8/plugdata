// Fork night C: play mode, the parts that need neither Pd nor JUCE (Source/Mcp/McpPlayMode.h).
//  - when Play holds (Run + the switch; never Edit, presentation or a graph);
//  - which boxes are ai.* widgets (their title strip moves them);
//  - the title strip (top 12 px, at most half a small box);
//  - the Shift band and what it selects;
//  - the badge's place at a fixed screen size;
//  - the strip's press: hold, move past 4 px, commit; a press without a move is handed to the widget as a click.
// Build + run: scripts/test-bridge-safety.sh
#include "../../Source/Mcp/McpPlayMode.h"

#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>

static int failures = 0;
#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
            ++failures;                                                        \
        }                                                                      \
    } while (0)

using namespace mcp::play;

namespace {

void playHoldsOnlyInRun()
{
    CHECK(active(true, true, false, false));   // Run + switch on
    CHECK(!active(false, true, false, false)); // the badge turned it off
    CHECK(!active(true, false, false, false)); // Edit: edit mode does all of it already
    CHECK(!active(true, true, true, false));   // presentation stays as it is
    CHECK(!active(true, true, false, true));   // a graph drawn inside another box
}

void aiWidgetClasses()
{
    for (char const* yes : { "ai-midi5", "ai.midi5", "ai-kitchen", "ai.kitchen", "ai.tap:gfx", "ai-loop2", "ai.loop~", "ai.knob", "ai-sense8", "ai.x_y" })
        CHECK(isAiWidgetClass(yes));
    for (char const* no : { "", "ai", "ai.", "ai-", "ai.Midi", "ai.9", "ai midi", "pd", "aim.x", "osc~", "ai.tap:gfx:gfx", "ai.a b",
             "ai.aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa" })
        CHECK(!isAiWidgetClass(no));
    CHECK(!isAiWidgetClass(nullptr));
}

void titleStrip()
{
    CHECK(inHandle(0.0f, 300.0f));
    CHECK(inHandle(11.9f, 300.0f));
    CHECK(!inHandle(12.0f, 300.0f));
    CHECK(!inHandle(-1.0f, 300.0f));
    // a small box keeps at least half of itself for her hand
    CHECK(inHandle(4.0f, 10.0f));
    CHECK(!inHandle(5.0f, 10.0f));
    CHECK(!inHandle(1.0f, 0.0f));
    CHECK(!inHandle(std::numeric_limits<float>::quiet_NaN(), 100.0f));
    CHECK(!inHandle(1.0f, std::numeric_limits<float>::infinity()));
}

void bandSelects()
{
    // any direction
    Rect const b = band(100.0f, 80.0f, 20.0f, 10.0f);
    CHECK(b.x == 20.0f && b.y == 10.0f && b.w == 80.0f && b.h == 70.0f);

    std::vector<Rect> const boxes {
        { 30.0f, 20.0f, 60.0f, 20.0f },   // inside
        { 90.0f, 70.0f, 50.0f, 20.0f },   // touched at a corner
        { 200.0f, 200.0f, 40.0f, 20.0f }, // far away
        { 0.0f, 0.0f, 10.0f, 10.0f },     // touches the band's corner only at its edge: not inside
    };
    auto const hit = selectInBand(b, boxes);
    CHECK(hit.size() == 2 && hit[0] == 0 && hit[1] == 1);

    // a shift-click (no band) selects nothing, even on a box
    CHECK(selectInBand(band(35.0f, 25.0f, 36.0f, 26.0f), boxes).empty());
    // a thin band (a line across) still selects what it crosses
    auto const line = selectInBand(band(0.0f, 30.0f, 300.0f, 30.0f), boxes);
    CHECK(line.size() == 1 && line[0] == 0);
    // empty boxes are never hit
    CHECK(selectInBand(b, { Rect { 50.0f, 50.0f, 0.0f, 0.0f } }).empty());
}

void badgeAtFixedScreenSize()
{
    Rect const view { 1000.0f, 500.0f, 800.0f, 600.0f };
    Rect const at1 = badgeRect(view, 1.0f);
    CHECK(at1.x == 1010.0f && at1.y == 500.0f + 600.0f - 30.0f && at1.w == kBadgeW && at1.h == kBadgeH);
    // zoomed in 2x: half as big in canvas units, the same on screen
    Rect const at2 = badgeRect(view, 2.0f);
    CHECK(std::fabs(at2.w - kBadgeW / 2.0f) < 1e-4f && std::fabs(at2.h - kBadgeH / 2.0f) < 1e-4f);
    CHECK(std::fabs(at2.x - 1005.0f) < 1e-4f && std::fabs(at2.bottom() - (view.bottom() - 5.0f)) < 1e-4f);
    CHECK(badgeRect(view, 0.0f).empty());
    CHECK(badgeRect(view, std::numeric_limits<float>::quiet_NaN()).empty());
    CHECK(badgeRect(Rect {}, 1.0f).empty());
    CHECK(at1.contains(1020.0f, 1080.0f));
    CHECK(!at1.contains(1000.0f, 1080.0f));
}

void stripPressMovesOrClicks()
{
    HandleGesture g;
    // not taken (Play off, not an ai.* widget, below the strip): everything passes to the widget
    CHECK(!g.down(false, 10.0f, 10.0f));
    CHECK(g.drag(50.0f, 50.0f) == HandleStep::Pass);
    CHECK(g.up(50.0f, 50.0f) == HandleStep::Pass);

    // a press held still, then let go: the widget gets it as a click
    CHECK(g.down(true, 10.0f, 10.0f));
    CHECK(g.holding() && !g.moving());
    CHECK(g.drag(12.0f, 12.0f) == HandleStep::Hold); // 2.8 px: still a click
    CHECK(g.up(12.0f, 12.0f) == HandleStep::Click);
    CHECK(!g.holding());

    // past 4 px it moves, whole px, and commits at the release
    CHECK(g.down(true, 10.0f, 10.0f));
    CHECK(g.drag(15.0f, 10.0f) == HandleStep::Move);
    CHECK(g.moving() && g.offsetX() == 5.0f && g.offsetY() == 0.0f);
    CHECK(g.drag(40.4f, -19.6f) == HandleStep::Move);
    CHECK(g.offsetX() == 30.0f && g.offsetY() == -30.0f);
    // once moving, it keeps moving even back near the start (no snapping back into a click)
    CHECK(g.drag(11.0f, 10.0f) == HandleStep::Move);
    CHECK(g.up(60.0f, 20.0f) == HandleStep::Commit);
    CHECK(g.offsetX() == 50.0f && g.offsetY() == 10.0f);

    // moved away and back to the very start: a commit of offset 0 (nothing moves, and it is no click: she dragged, the widget's
    // control in the strip must not fire)
    CHECK(g.down(true, 10.0f, 10.0f));
    CHECK(g.drag(30.0f, 10.0f) == HandleStep::Move);
    CHECK(g.up(10.0f, 10.0f) == HandleStep::Commit);
    CHECK(g.offsetX() == 0.0f && g.offsetY() == 0.0f);

    // cancel (the box went away under the press): the release passes
    CHECK(g.down(true, 10.0f, 10.0f));
    CHECK(g.drag(30.0f, 10.0f) == HandleStep::Move);
    g.cancel();
    CHECK(g.up(30.0f, 10.0f) == HandleStep::Pass);
    CHECK(g.drag(30.0f, 10.0f) == HandleStep::Pass);
}

} // namespace

int main()
{
    playHoldsOnlyInRun();
    aiWidgetClasses();
    titleStrip();
    bandSelects();
    badgeAtFixedScreenSize();
    stripPressMovesOrClicks();
    if (failures) {
        std::printf("play_mode_test: %d FAILED\n", failures);
        return 1;
    }
    std::printf("play_mode_test: ok\n");
    return 0;
}
