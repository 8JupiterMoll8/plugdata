// Night 2026-12-03: /pd/lua_reload <canvas> <corrId> <tempId>, PlugData's own "Reload lua object" (LuaObject.h getMenuOptions) as a bridge verb.
// The JUCE-free part (Source/Mcp/McpLuaReload.h): what the reply may claim. It proves the box was recreated (not just that a message went
// out), the cables kept, the id kept; anything it cannot prove is said as what it is, never as ok.
// Build + run: scripts/test-bridge-safety.sh
#include "../../Source/Mcp/McpLuaReload.h"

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

using namespace mcp::luareload;

namespace {

bool has(std::string const& s, char const* part)
{
    return s.find(part) != std::string::npos;
}

ReloadFacts good()
{
    ReloadFacts f;
    f.canvasFound = true;
    f.boxFound = true;
    f.isPdLua = true;
    f.visible = true;
    f.reloaderBound = true;
    f.recreateRan = true;
    f.newBoxFound = true;
    f.newIsPdLua = true;
    f.classReplaced = true;
    f.boxReplaced = true;
    f.cordsBefore = 3;
    f.cordsAfter = 3;
    f.idKept = true;
    return f;
}

void aCleanReloadIsOk()
{
    auto const v = verdictOf(good());
    CHECK(v.ok);
    CHECK(v.reason == "ok");
    CHECK(v.recreated);
    CHECK(v.cablesKept);
}

void recreatedNeedsAProof()
{
    // neither the class nor the box pointer changed: the allocator may have handed the same address back, but nothing shows a reload happened
    auto f = good();
    f.classReplaced = false;
    f.boxReplaced = false;
    auto const v = verdictOf(f);
    CHECK(!v.ok);
    CHECK(v.reason == "unproven");
    CHECK(!v.recreated);
    // either one alone is a proof
    f = good();
    f.classReplaced = false;
    CHECK(verdictOf(f).ok);
    f = good();
    f.boxReplaced = false;
    CHECK(verdictOf(f).ok);
}

void everyRefusalSaysWhy()
{
    auto f = good();
    f.canvasFound = false;
    CHECK(verdictOf(f).reason == "no_canvas" && !verdictOf(f).ok);
    f = good();
    f.boxFound = false;
    CHECK(verdictOf(f).reason == "no_box");
    f = good();
    f.isPdLua = false; // a [lop~] is not a Lua object: nothing is touched
    CHECK(verdictOf(f).reason == "not_lua");
    f = good();
    f.visible = false; // an object that is not on screen has no rtext to recreate through
    CHECK(verdictOf(f).reason == "not_visible");
    f = good();
    f.recreateRan = false;
    CHECK(verdictOf(f).reason == "recreate_failed");
    f = good();
    f.newBoxFound = false;
    CHECK(verdictOf(f).reason == "box_lost");
    f = good();
    f.newIsPdLua = false; // the script no longer loads: Pd left an error box
    CHECK(verdictOf(f).reason == "class_not_created");
    for (auto const& r : { std::string("no_canvas"), std::string("no_box"), std::string("not_lua"), std::string("not_visible"),
             std::string("recreate_failed"), std::string("box_lost"), std::string("class_not_created") })
        CHECK(!r.empty());
}

void lostCablesAreNotOk()
{
    auto f = good();
    f.cordsAfter = 2;
    auto const v = verdictOf(f);
    CHECK(!v.ok);
    CHECK(v.reason == "cables_lost");
    CHECK(!v.cablesKept);
    CHECK(v.recreated); // it was recreated; the cables are what went wrong
    // a box with no cables keeps "all of them"
    f = good();
    f.cordsBefore = 0;
    f.cordsAfter = 0;
    CHECK(verdictOf(f).ok);
    // more cables than before is not "kept" either (it would be another box's cable)
    f = good();
    f.cordsAfter = 4;
    CHECK(verdictOf(f).reason == "cables_lost");
}

void theIdMustSurvive()
{
    auto f = good();
    f.idKept = false;
    auto const v = verdictOf(f);
    CHECK(!v.ok);
    CHECK(v.reason == "id_lost");
}

void noReloaderIsStillAReload()
{
    // pdluax / pdluaxjit are the loaders' receivers; without one bound the box is still recreated from its script as it is on disk
    auto f = good();
    f.reloaderBound = false;
    auto const v = verdictOf(f);
    CHECK(v.ok);
    auto const j = replyJson("a1", "ai.midi5", f, v);
    CHECK(has(j, "\"reloadSent\":false"));
}

void replyJsonCarriesTheProof()
{
    auto const f = good();
    auto const v = verdictOf(f);
    auto const j = replyJson("a1", "ai.midi5", f, v);
    CHECK(has(j, "\"ok\":true"));
    CHECK(has(j, "\"reason\":\"ok\""));
    CHECK(has(j, "\"tempId\":\"a1\""));
    CHECK(has(j, "\"class\":\"ai.midi5\""));
    CHECK(has(j, "\"reloadSent\":true"));
    CHECK(has(j, "\"recreated\":true"));
    CHECK(has(j, "\"classReplaced\":true"));
    CHECK(has(j, "\"boxReplaced\":true"));
    CHECK(has(j, "\"cablesKept\":true"));
    CHECK(has(j, "\"cordsBefore\":3"));
    CHECK(has(j, "\"cordsAfter\":3"));
    CHECK(has(j, "\"idKept\":true"));
}

void replyJsonEscapes()
{
    auto const f = good();
    auto const j = replyJson("a\"1\\", "x\ny", f, verdictOf(f));
    CHECK(has(j, "a\\\"1\\\\"));
    CHECK(has(j, "x\\ny"));
    CHECK(!has(j, "\n"));
}

void refusalJson()
{
    ReloadFacts f; // nothing found
    auto const v = verdictOf(f);
    auto const j = replyJson("zz", "", f, v);
    CHECK(has(j, "\"ok\":false"));
    CHECK(has(j, "\"reason\":\"no_canvas\""));
    CHECK(has(j, "\"recreated\":false"));
}

void idShapeIsChecked()
{
    CHECK(tempIdOk("a1"));
    CHECK(tempIdOk("lua_3"));
    CHECK(!tempIdOk(""));
    CHECK(!tempIdOk(std::string(129, 'a')));
    CHECK(!tempIdOk("a b"));
    CHECK(!tempIdOk("a\nb"));
}

} // namespace

int main()
{
    aCleanReloadIsOk();
    recreatedNeedsAProof();
    everyRefusalSaysWhy();
    lostCablesAreNotOk();
    theIdMustSurvive();
    noReloaderIsStillAReload();
    replyJsonCarriesTheProof();
    replyJsonEscapes();
    refusalJson();
    idShapeIsChecked();
    if (failures) {
        std::printf("lua_reload_test: %d FAILED\n", failures);
        return 1;
    }
    std::printf("lua_reload_test: ok\n");
    return 0;
}
