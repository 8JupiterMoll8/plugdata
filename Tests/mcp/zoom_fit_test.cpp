// Fork night (2026-12-03): the region "zoom to fit" frames (Source/Mcp/McpZoomFit.h), JUCE-free.
//  - only real Pd objects count: shown, finite, non-empty boxes. Never the canvas origin marker (unless there is no
//    box at all), never an overlay of ours (the Play badge, Alphi, the pill, the talk line, ghosts, annotations,
//    regions, the toy-box ghost are painted by the MCP layer or sit beside the objects: they are never handed in);
//  - a hidden or degenerate box (zero size, NaN, infinite) is dropped, so one stray box cannot pull the fit away;
//  - presentation mode keeps upstream's rule (the origin square only);
//  - an empty canvas falls back to the origin square, as before;
//  - night 2026-12-03: when something is selected, the fit frames the selection (the union of the selected boxes that count),
//    else all objects. A selected box that does not count (hidden, degenerate) is not a selection.
// Build + run: scripts/test-bridge-safety.sh
#include "../../Source/Mcp/McpZoomFit.h"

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

using namespace mcp::zoomfit;

namespace {

bool same(Rect a, Rect b)
{
    return std::fabs(a.x - b.x) < 1e-3f && std::fabs(a.y - b.y) < 1e-3f && std::fabs(a.w - b.w) < 1e-3f && std::fabs(a.h - b.h) < 1e-3f;
}

constexpr float kOx = 64000.0f; // the canvas origin, as plugdata puts it (infiniteCanvasSize / 2)
constexpr float kOy = 64000.0f;

void objectsOnlyNotTheOrigin()
{
    // The owner's canvas: [notein], [pack f f] and a widget at the bottom right, all well away from the origin marker.
    std::vector<Box> const boxes = {
        { { kOx + 300, kOy + 100, 60, 24 }, true },
        { { kOx + 300, kOy + 160, 70, 24 }, true },
        { { kOx + 700, kOy + 400, 460, 330 }, true },
    };
    auto const r = region(boxes, kOx, kOy, false);
    CHECK(same(r, { kOx + 300, kOy + 100, 860, 630 })); // the union of the three, nothing else
    CHECK(r.x > kOx + 100);                              // the origin is not inside the region
}

void oneObject()
{
    std::vector<Box> const boxes = { { { kOx + 40, kOy + 50, 460, 330 }, true } };
    CHECK(same(region(boxes, kOx, kOy, false), { kOx + 40, kOy + 50, 460, 330 }));
}

void hiddenAndDegenerateBoxesAreDropped()
{
    float const nan = std::numeric_limits<float>::quiet_NaN();
    float const inf = std::numeric_limits<float>::infinity();
    std::vector<Box> const boxes = {
        { { kOx + 100, kOy + 100, 50, 20 }, true },
        { { kOx + 9000, kOy + 9000, 50, 20 }, false }, // not shown: a hidden box far away
        { { kOx - 5000, kOy, 0, 20 }, true },          // no width
        { { kOx, kOy - 5000, 20, 0 }, true },          // no height
        { { nan, kOy, 20, 20 }, true },
        { { kOx, kOy, inf, 20 }, true },
        { { kOx, kOy, -10, 20 }, true },
    };
    CHECK(same(region(boxes, kOx, kOy, false), { kOx + 100, kOy + 100, 50, 20 }));
}

void emptyCanvasFallsBackToTheOriginSquare()
{
    std::vector<Box> const none;
    CHECK(same(region(none, kOx, kOy, false), { kOx, kOy, kOriginSide, kOriginSide }));
    // every box hidden: the same fallback, not a fit on hidden boxes
    std::vector<Box> const hidden = { { { kOx + 500, kOy + 500, 50, 20 }, false } };
    CHECK(same(region(hidden, kOx, kOy, false), { kOx, kOy, kOriginSide, kOriginSide }));
}

void presentationKeepsUpstreamsRule()
{
    std::vector<Box> const boxes = { { { kOx + 300, kOy + 100, 60, 24 }, true } };
    CHECK(same(region(boxes, kOx, kOy, true), { kOx, kOy, kOriginSide, kOriginSide }));
}

void negativeAndMixedPositions()
{
    // objects left of / above the origin frame as they are (the origin marker does not stretch the region)
    std::vector<Box> const boxes = {
        { { kOx - 400, kOy - 300, 80, 20 }, true },
        { { kOx - 100, kOy - 200, 80, 20 }, true },
    };
    CHECK(same(region(boxes, kOx, kOy, false), { kOx - 400, kOy - 300, 380, 120 }));
}

void selectionIsFramedWhenSomethingIsSelected()
{
    std::vector<Box> const boxes = {
        { { kOx + 100, kOy + 100, 50, 20 }, true, false },
        { { kOx + 400, kOy + 300, 60, 24 }, true, true },
        { { kOx + 500, kOy + 340, 40, 20 }, true, true },
        { { kOx + 900, kOy + 900, 80, 20 }, true, false },
    };
    CHECK(same(region(boxes, kOx, kOy, false), { kOx + 400, kOy + 300, 140, 60 })); // the two selected, nothing else
}

void nothingSelectedFramesAll()
{
    std::vector<Box> const boxes = {
        { { kOx + 100, kOy + 100, 50, 20 }, true, false },
        { { kOx + 400, kOy + 300, 60, 24 }, true, false },
    };
    CHECK(same(region(boxes, kOx, kOy, false), { kOx + 100, kOy + 100, 360, 224 }));
}

void aSelectedBoxThatDoesNotCountIsNoSelection()
{
    float const nan = std::numeric_limits<float>::quiet_NaN();
    std::vector<Box> const boxes = {
        { { kOx + 100, kOy + 100, 50, 20 }, true, false },
        { { kOx + 400, kOy + 300, 60, 24 }, false, true }, // selected but hidden
        { { nan, kOy, 20, 20 }, true, true },              // selected but degenerate
        { { kOx + 700, kOy, 0, 20 }, true, true },         // selected but no area
    };
    CHECK(same(region(boxes, kOx, kOy, false), { kOx + 100, kOy + 100, 50, 20 })); // all (the one that counts), not the stray selection
}

void everythingSelectedIsTheSameAsAll()
{
    std::vector<Box> const boxes = {
        { { kOx + 100, kOy + 100, 50, 20 }, true, true },
        { { kOx + 400, kOy + 300, 60, 24 }, true, true },
    };
    CHECK(same(region(boxes, kOx, kOy, false), { kOx + 100, kOy + 100, 360, 224 }));
}

void presentationIgnoresTheSelection()
{
    std::vector<Box> const boxes = { { { kOx + 300, kOy + 100, 60, 24 }, true, true } };
    CHECK(same(region(boxes, kOx, kOy, true), { kOx, kOy, kOriginSide, kOriginSide }));
}

void oneSelectedBoxIsFramedAlone()
{
    std::vector<Box> const boxes = {
        { { kOx + 100, kOy + 100, 50, 20 }, true, false },
        { { kOx + 400, kOy + 300, 60, 24 }, true, true },
    };
    CHECK(same(region(boxes, kOx, kOy, false), { kOx + 400, kOy + 300, 60, 24 }));
}

} // namespace

int main()
{
    objectsOnlyNotTheOrigin();
    oneObject();
    hiddenAndDegenerateBoxesAreDropped();
    emptyCanvasFallsBackToTheOriginSquare();
    presentationKeepsUpstreamsRule();
    negativeAndMixedPositions();
    selectionIsFramedWhenSomethingIsSelected();
    nothingSelectedFramesAll();
    aSelectedBoxThatDoesNotCountIsNoSelection();
    everythingSelectedIsTheSameAsAll();
    presentationIgnoresTheSelection();
    oneSelectedBoxIsFramedAlone();
    if (failures) {
        std::printf("zoom_fit_test: %d FAILED\n", failures);
        return 1;
    }
    std::printf("zoom_fit_test: ok\n");
    return 0;
}
