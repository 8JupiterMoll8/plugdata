// 2026-12-06 (widget x-ray, mcp-server docs/plans/WIDGET-XRAY.md step 5 / C1): /pd/lua_layers <corrId> <tempId> [canvas], what the HOST holds of one pd-lua
// box's drawing. The JUCE-free part (Source/Mcp/McpLuaLayers.h): the facts the LuaObject accessor reads, what the reply may claim, the JSON.
//  - a refusal always has its reason (no_canvas | no_box | not_lua | no_view): an empty list is never an answer for a box the host has no view of;
//  - commands are the drawing commands of the last FINISHED frame, order is the place in the walk of render() (0 first), age is since the last end_paint,
//    a half frame (a frame that began and never ended) is `pending`, a layer that never ended has age -1 and order -1;
//  - `shown` and `views` come from the accessor as they are; the reply is valid JSON with the strings escaped.
// Build + run: scripts/test-bridge-safety.sh
#include "../../Source/Mcp/McpLuaLayers.h"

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

using namespace mcp::lualayers;

namespace {

bool has(std::string const& s, char const* part)
{
    return s.find(part) != std::string::npos;
}

Facts goodFacts()
{
    Facts f;
    f.canvasFound = true;
    f.boxFound = true;
    f.isPdLua = true;
    return f;
}

LayerState layerOf(int layer, int commands, int order, double lastEnd, int buffer = 0, bool open = false)
{
    LayerState s;
    s.layer = layer;
    s.frameCommands = commands;
    s.frameOrder = order;
    s.lastEndMs = lastEnd;
    s.bufferCommands = buffer;
    s.bufferOpen = open;
    return s;
}

ViewRead healthy()
{
    ViewRead v;
    v.views = 1;
    v.shown = true;
    v.nowMs = 10000.0;
    v.layers = { layerOf(1, 24, 0, 9950.0), layerOf(2, 3, 1, 9980.4), layerOf(3, 0, 2, 9999.0) };
    return v;
}

void refusalsNameTheirReason()
{
    ViewRead const empty;
    Facts f;
    CHECK(std::string(refusalOf(f, empty)) == "no_canvas");
    f.canvasFound = true;
    CHECK(std::string(refusalOf(f, empty)) == "no_box");
    f.boxFound = true;
    CHECK(std::string(refusalOf(f, empty)) == "not_lua");
    f.isPdLua = true;
    CHECK(std::string(refusalOf(f, empty)) == "no_view"); // a Lua box nobody draws: not an empty answer
    CHECK(refusalOf(f, healthy()) == nullptr);
}

void aRefusalIsOkFalseWithAnError()
{
    auto const j = replyFor(Facts {}, ViewRead {}, "obj_7", "");
    CHECK(has(j, "\"ok\":false"));
    CHECK(has(j, "\"reason\":\"no_canvas\""));
    CHECK(has(j, "\"error\":\"no such canvas\""));
    CHECK(has(j, "\"tempId\":\"obj_7\""));
    CHECK(!has(j, "\"layers\""));
    auto const noView = replyFor(goodFacts(), ViewRead {}, "obj_7", "nature.ball");
    CHECK(has(noView, "\"reason\":\"no_view\"") && has(noView, "\"error\":\"") && !has(noView, "\"ok\":true"));
}

void anAnswerCarriesEveryLayer()
{
    auto const j = replyFor(goodFacts(), healthy(), "obj_7", "nature.ball");
    CHECK(has(j, "\"ok\":true"));
    CHECK(has(j, "\"tempId\":\"obj_7\"") && has(j, "\"class\":\"nature.ball\""));
    CHECK(has(j, "\"shown\":true") && has(j, "\"views\":1"));
    CHECK(has(j, "{\"layer\":1,\"commands\":24,\"order\":0,\"ageMs\":50,\"pending\":false,\"pendingCommands\":0}"));
    CHECK(has(j, "{\"layer\":2,\"commands\":3,\"order\":1,\"ageMs\":20,\"pending\":false,\"pendingCommands\":0}")); // 10000 - 9980.4 rounds to 20
    CHECK(has(j, "{\"layer\":3,\"commands\":0,\"order\":2,\"ageMs\":1,\"pending\":false,\"pendingCommands\":0}"));
}

void theDrawOrderIsReportedAsItIs()
{
    // the bug of the background tab: the layers were drawn 2, 3, 1 (insertion order). The read says so; the server's finding names it.
    ViewRead v = healthy();
    v.layers = { layerOf(1, 24, 2, 9950.0), layerOf(2, 3, 0, 9980.0), layerOf(3, 5, 1, 9990.0) };
    auto const rows = rowsOf(v);
    CHECK(rows.size() == 3);
    CHECK(rows[0].layer == 1 && rows[0].order == 2);
    CHECK(rows[1].layer == 2 && rows[1].order == 0);
    CHECK(rows[2].layer == 3 && rows[2].order == 1);
}

void aHalfFrameIsPending()
{
    ViewRead v = healthy();
    v.layers = { layerOf(1, 24, 0, 9000.0, 7, true), layerOf(2, 0, -1, 0.0, 0, true) }; // layer 1 stopped mid-paint after a good frame; layer 2 began, drew nothing, never ended
    auto const rows = rowsOf(v);
    CHECK(rows.size() == 2);
    CHECK(rows[0].pending && rows[0].pendingCommands == 7 && rows[0].commands == 24 && rows[0].ageMs == 1000);
    CHECK(rows[1].pending && rows[1].pendingCommands == 0); // an open buffer with no drawing yet is still a half frame
    CHECK(rows[1].order == -1 && rows[1].ageMs == -1 && rows[1].commands == 0);
    CHECK(has(replyJson("obj_1", "nature.ball", v), "\"order\":-1,\"ageMs\":-1,\"pending\":true"));
}

void aLayerThatNeverEndedHasNoAge()
{
    ViewRead v = healthy();
    v.layers = { layerOf(1, 0, -1, 0.0) };
    auto const r = rowsOf(v);
    CHECK(r.size() == 1 && r[0].ageMs == -1 && !r[0].pending && r[0].order == -1);
}

void aClockThatRanBackwardsIsNeverNegativeExceptNever()
{
    ViewRead v = healthy();
    v.nowMs = 100.0;
    v.layers = { layerOf(1, 4, 0, 250.0) }; // stamped after `now` was read (another thread): age 0, not -150
    CHECK(rowsOf(v)[0].ageMs == 0);
}

void rowsAreSortedAndBounded()
{
    ViewRead v = healthy();
    v.layers.clear();
    for (int layer = 12; layer >= 1; --layer) v.layers.push_back(layerOf(layer, 1, layer, 9990.0));
    auto const rows = rowsOf(v);
    CHECK(rows.size() == kMaxRows);
    CHECK(rows.front().layer == 1 && rows.back().layer == static_cast<int>(kMaxRows));
}

void aBackgroundTabIsNotShown()
{
    ViewRead v = healthy();
    v.shown = false;
    auto const j = replyJson("obj_7", "nature.ball", v);
    CHECK(has(j, "\"shown\":false") && has(j, "\"layers\":[{"));
}

void stringsAreEscapedAndNamesBounded()
{
    auto const j = replyJson("a\"b\\c", "x\ny", healthy());
    CHECK(has(j, "\"tempId\":\"a\\\"b\\\\c\"") && has(j, "\"class\":\"x\\ny\""));
    CHECK(canvasNameOk("main") && canvasNameOk("patch.pd:2"));
    CHECK(canvasNameOk("/home/x/my songs/b\xc3\xa4ss.pd")); // a path with a blank and an umlaut is a canvas name
    CHECK(!canvasNameOk("") && !canvasNameOk("tab\there") && !canvasNameOk(std::string(1025, 'x')));
}

} // namespace

int main()
{
    refusalsNameTheirReason();
    aRefusalIsOkFalseWithAnError();
    anAnswerCarriesEveryLayer();
    theDrawOrderIsReportedAsItIs();
    aHalfFrameIsPending();
    aLayerThatNeverEndedHasNoAge();
    aClockThatRanBackwardsIsNeverNegativeExceptNever();
    rowsAreSortedAndBounded();
    aBackgroundTabIsNotShown();
    stringsAreEscapedAndNamesBounded();
    if (failures) {
        std::printf("lua_layers_test: %d FAILED\n", failures);
        return 1;
    }
    std::printf("lua_layers_test: ok\n");
    return 0;
}
