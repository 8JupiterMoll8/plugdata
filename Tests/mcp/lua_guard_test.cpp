// Unit tests for the pd-lua runaway guard (Source/Pd/PdLuaGuard.h, roadmap G1, 2026-12-03), run against the REAL Lua 5.5 that
// pd-lua ships (Libraries/pd-lua/luas/lua), JUCE-free and Pd-free.
//
// The failure it prevents: pd-lua runs every widget callback (message, clock, receive, paint, mouse, constructor, file
// load) on Pd's thread with no limit. An endless loop in a generated widget (`while true do end`) hung the whole PlugData
// and stopped the audio. The guard puts a count hook around every call from C into Lua; the instruction counter restarts
// at each outermost entry and past a budget the hook raises a Lua error, so lua_pcall returns, pd-lua prints the error
// on the console and the object stays.
//  - a runaway loop (several shapes) is stopped with the "runaway: stopped after N instructions in CLASS:KIND" error;
//  - the same state runs normal code right after it, and stops a second runaway too (the hook survives its own error);
//  - ordinary heavy work (1e6 to 3e6 loop turns, ~7 to 21 M instructions) is NOT stopped;
//  - the budget is per entry: two heavy entries in a row both pass, though together they pass the budget;
//  - a script that swallows the trip with its own pcall is stopped anyway (a tripped entry stays dead);
//  - a nested entry (Lua -> Pd -> another object's Lua) trips on the ONE budget of the outermost entry: the inner call is
//    stopped, and the outer call dies at its next instruction (the budget of the whole entry is spent);
//  - audio entries (perform) get a much smaller budget than the rest;
//  - (review M1) a destructor runs with its OWN fresh budget even while the outer entry is dead, so the cleanup that frees the
//    object's clocks and receives is never skipped; the dead state of the outer entry is restored afterwards;
//  - (review M2) a runaway that hides in coroutines is stopped as fast as a plain loop (the trip also reaches the main thread);
//  - (review LOW) debug.sethook cannot switch the guard off (pdlua_guard_harden).
// Build + run: scripts/test-bridge-safety.sh (the Lua sources come from the pd-lua checkout or the build clone).
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <string>
#include <unistd.h>

extern "C" {
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

#include "../../Source/Pd/PdLuaGuard.h"

static int failures = 0;
#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
            ++failures;                                                        \
        }                                                                      \
    } while (0)

namespace {

// A runaway that is NOT stopped would hang the test for good: the alarm turns that into a plain failure.
void onAlarm(int)
{
    static char const msg[] = "  FAIL lua_guard_test: a runaway loop was not stopped (hung (25 s alarm))\nlua_guard_test: FAILED\n";
    if (write(2, msg, sizeof(msg) - 1) < 0) { }
    _exit(1);
}

// Loads `code` as a chunk and calls it through the guard, as pd-lua calls pd._dispatcher. Returns the pcall status;
// the result (return value or error message) is left in `out`.
int callGuarded(lua_State* L, char const* code, std::string& out, int audio = 0)
{
    int const top = lua_gettop(L);
    if (luaL_loadstring(L, code) != 0) {
        out = lua_tostring(L, -1);
        lua_settop(L, top);
        return -1;
    }
    int const status = pdlua_guard_pcall(L, 0, 1, audio, "widget", "dispatcher", "float");
    out = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
    lua_settop(L, top);
    return status;
}

// A C function a Lua method can call, as pd.send reaches another pd-lua object: it runs a nested guarded entry.
int nestedRunaway(lua_State* L)
{
    luaL_loadstring(L, "while true do end");
    int const status = pdlua_guard_pcall(L, 0, 0, 0, "inner", "dispatcher", "bang");
    lua_pushinteger(L, status);
    return 1;
}

int nestedOk(lua_State* L)
{
    luaL_loadstring(L, "return 'inner ok'");
    pdlua_guard_pcall(L, 0, 1, 0, "inner", "dispatcher", "bang");
    return 1;
}

// What Pd does when a message fans out ([t f f]): the right branch runs another object's method that runs away (the entry is
// dead from then on), the left branch deletes a third object, whose destructor must still run completely. `loopingDestructor`
// makes that destructor run away itself. Returns the two statuses and whether the cleanup finished.
int fanOut(lua_State* L, bool loopingDestructor)
{
    luaL_loadstring(L, "while true do end");
    int const runawayStatus = pdlua_guard_pcall(L, 0, 0, 0, "inner", "dispatcher", "float");
    lua_getglobal(L, loopingDestructor ? "loop_destructor" : "destructor");
    int const destructorStatus = pdlua_guard_pcall_isolated(L, 0, 0, "victim", "destructor", nullptr);
    lua_pop(L, 0);
    lua_pushinteger(L, runawayStatus);
    lua_pushinteger(L, destructorStatus);
    lua_getglobal(L, "cleaned");
    return 3;
}
int fanOutCleanDestructor(lua_State* L) { return fanOut(L, false); }
int fanOutLoopingDestructor(lua_State* L) { return fanOut(L, true); }

lua_State* newState()
{
    lua_State* L = luaL_newstate();
    luaL_openlibs(L);
    pdlua_guard_harden(L); // as pdlua.c does right after luaL_openlibs
    lua_register(L, "fan_out", fanOutCleanDestructor);
    lua_register(L, "fan_out_looping", fanOutLoopingDestructor);
    luaL_dostring(L, "cleaned = false\n"
                     "function destructor() local t = {} for i = 1, 1000 do t[i] = i end cleaned = true end\n" // clocks, receives, destroy
                     "function loop_destructor() cleaned = 'partly' while true do end end\n");
    lua_register(L, "nested_runaway", nestedRunaway);
    lua_register(L, "nested_ok", nestedOk);
    return L;
}

void runawayLoopsAreStopped()
{
    std::printf("runaway loops are stopped with the runaway error\n");
    lua_State* L = newState();
    char const* loops[] = {
        "while true do end",
        "repeat until false",
        "for i = 1, math.huge do end",
        "local x = 0 while true do x = x + 1 end",
        "local t = {} local i = 0 while true do i = i + 1 t[i % 64] = math.sin(i) end",
        "local function f(n) if n < 0 then return 0 end return f(n + 1) end pcall(f, 1) while true do end", // a tail-call loop the script's own pcall swallows, then a plain loop
        "while true do pcall(function() while true do end end) end", // the script swallows every trip: the entry stays dead (the hook re-raises at every instruction)
    };
    for (char const* code : loops) {
        std::string msg;
        int const top = lua_gettop(L);
        int const status = callGuarded(L, code, msg);
        CHECK(status != 0);
        CHECK(msg.find("runaway: stopped after ") != std::string::npos);
        CHECK(msg.find("instructions in widget:dispatcher float") != std::string::npos);
        CHECK(lua_gettop(L) == top); // the stack is balanced: nothing leaks per runaway
        if (status == 0) std::printf("  not stopped: %s\n", code);
    }
    lua_close(L);
}

void errorNamesTheSpot()
{
    std::printf("the error names the file and line of the loop\n");
    lua_State* L = newState();
    int const top = lua_gettop(L);
    luaL_loadbuffer(L, "local x = 1\nwhile true do x = x + 1 end", 39, "=widget.pd_lua");
    int const status = pdlua_guard_pcall(L, 0, 0, 0, "widget", "dispatcher", nullptr);
    std::string const msg = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
    lua_settop(L, top);
    CHECK(status != 0);
    CHECK(msg.find("widget.pd_lua:2") != std::string::npos);
    CHECK(msg.find("in widget:dispatcher") != std::string::npos);
    lua_close(L);
}

void normalCodeWorksAfterARunaway()
{
    std::printf("the same state runs normal code after a runaway, and stops a second runaway\n");
    lua_State* L = newState();
    std::string msg;
    CHECK(callGuarded(L, "while true do end", msg) != 0);
    CHECK(pdlua_guard_tripped() == 1);
    CHECK(callGuarded(L, "return 6 * 7", msg) == 0);
    CHECK(msg == "42");
    CHECK(pdlua_guard_tripped() == 0); // the flag is per entry: a normal call after the trip is not "tripped"
    CHECK(callGuarded(L, "repeat until false", msg) != 0); // the hook still works after its own error
    CHECK(msg.find("runaway: stopped after ") != std::string::npos);
    CHECK(callGuarded(L, "return string.rep('ab', 3)", msg) == 0);
    CHECK(msg == "ababab");
    // plain Lua errors are untouched: the message is the user's, the guard adds nothing
    CHECK(callGuarded(L, "error('boom')", msg) != 0);
    CHECK(msg.find("boom") != std::string::npos);
    CHECK(msg.find("runaway") == std::string::npos);
    CHECK(pdlua_guard_tripped() == 0);
    lua_close(L);
}

void heavyWorkIsNotStopped()
{
    std::printf("ordinary heavy work is not stopped (1e6 and 3e6 loop turns)\n");
    lua_State* L = newState();
    std::string msg;
    CHECK(callGuarded(L, "local s = 0 for i = 1, 1e6 do s = s + i % 7 end return s", msg) == 0);
    CHECK(msg == "2999998"); // sum of i % 7 for i = 1..1e6 (142857 full cycles of 21, plus 1), exact: not cut short
    CHECK(callGuarded(L, "local t = {} for i = 1, 3e6 do t[i % 100 + 1] = i * 2 end return #t", msg) == 0);
    CHECK(msg == "100");
    // a physics-like widget tick: 400 x 400 pair checks with a distance test
    CHECK(callGuarded(L, "local n = 0 for i = 1, 400 do for j = 1, 400 do local dx, dy = i - j, (i * j) % 9 if dx * dx + dy * dy < 50 then n = n + 1 end end end return tostring(n > 0)", msg) == 0);
    CHECK(msg == "true");
    CHECK(pdlua_guard_tripped() == 0);
    lua_close(L);
}

void budgetIsPerEntry()
{
    std::printf("the counter restarts at every entry\n");
    lua_State* L = newState();
    std::string msg;
    // ~35 M instructions each: two of them are over the budget together, each alone is under it
    char const* heavy = "local s = 0 for i = 1, 5e6 do s = s + i end return tostring(s > 0)";
    for (int i = 0; i < 4; ++i) {
        CHECK(callGuarded(L, heavy, msg) == 0);
        CHECK(msg == "true");
    }
    lua_close(L);
}

void nestedEntryShareTheOneBudget()
{
    std::printf("a nested entry trips on the one budget of the outermost entry\n");
    lua_State* L = newState();
    std::string msg;
    // outer: a message handler that sends to another object whose handler loops. The inner call is stopped (status 2 =
    // LUA_ERRRUN); the budget of the whole entry is spent, so the outer handler dies at its next instruction.
    CHECK(callGuarded(L, "local st = nested_runaway() return 'outer done, inner status ' .. st", msg) != 0);
    CHECK(msg.find("runaway: stopped after ") != std::string::npos);
    CHECK(msg.find("in widget:dispatcher float") != std::string::npos); // the outer entry's label: the inner one already returned
    // a nested call that does NOT run away leaves the outer call alone
    CHECK(callGuarded(L, "return nested_ok()", msg) == 0);
    CHECK(msg == "inner ok");
    // after the whole thing, nothing is armed: the next entry gets a fresh budget
    CHECK(callGuarded(L, "local s = 0 for i = 1, 1e6 do s = s + 1 end return s", msg) == 0);
    CHECK(msg == "1000000");
    lua_close(L);
}

void audioEntriesGetASmallBudget()
{
    std::printf("an audio entry (perform) gets a much smaller budget\n");
    lua_State* L = newState();
    std::string msg;
    // ~7 M instructions: fine for a normal entry, far too much for one audio block
    char const* work = "local s = 0 for i = 1, 1e6 do s = s + i % 7 end return s";
    CHECK(callGuarded(L, work, msg, 0) == 0);
    CHECK(callGuarded(L, work, msg, 1) != 0);
    CHECK(msg.find("runaway: stopped after ") != std::string::npos);
    CHECK(pdlua_guard_tripped() == 1);
    // a real perform is tiny: 64 samples with some arithmetic each
    CHECK(callGuarded(L, "local o = {} for i = 1, 64 do o[i] = math.sin(i * 0.01) * 0.5 end return #o", msg, 1) == 0);
    CHECK(msg == "64");
    CHECK(pdlua_guard_budget(1) < pdlua_guard_budget(0) / 10);
    lua_close(L);
}

void destructorKeepsItsOwnBudget()
{
    std::printf("a destructor in a dead entry still runs to its end (M1)\n");
    lua_State* L = newState();
    std::string msg;
    // the outer entry is a message handler that fans out: B runs away, then C is deleted. C's destructor must finish.
    CHECK(callGuarded(L, "local a, b, c = fan_out() return a .. ' ' .. b .. ' ' .. tostring(c)", msg) != 0); // the outer entry is dead: it ends in the runaway error
    CHECK(msg.find("runaway: stopped after ") != std::string::npos);
    lua_getglobal(L, "cleaned");
    CHECK(lua_toboolean(L, -1) == 1); // the destructor ran to its end although the entry was dead
    lua_pop(L, 1);
    // the same, reading the statuses from C: the runaway is stopped (2), the destructor succeeds (0)
    luaL_dostring(L, "cleaned = false");
    int const top = lua_gettop(L);
    lua_pushcfunction(L, fanOutCleanDestructor);
    int const status = pdlua_guard_pcall(L, 0, 3, 0, "outer", "dispatcher", "float");
    CHECK(status == 0);
    CHECK(lua_tointeger(L, top + 1) == LUA_ERRRUN); // the runaway
    CHECK(lua_tointeger(L, top + 2) == LUA_OK);     // the destructor
    lua_settop(L, top);
    // a destructor that runs away itself is stopped on its own budget, and the outer entry stays dead afterwards
    std::string msg2;
    auto const t0 = std::chrono::steady_clock::now();
    CHECK(callGuarded(L, "local a, b = fan_out_looping() return 'unreachable'", msg2) != 0);
    long const ms = (long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    CHECK(msg2.find("runaway: stopped after ") != std::string::npos);
    CHECK(msg2.find("unreachable") == std::string::npos);
    CHECK(ms < 4000); // two budgets (the runaway and its destructor), not a hang
    // at depth 0 the isolated call is an ordinary entry
    luaL_dostring(L, "cleaned = false");
    lua_getglobal(L, "destructor");
    CHECK(pdlua_guard_pcall_isolated(L, 0, 0, "victim", "destructor", nullptr) == 0);
    lua_getglobal(L, "cleaned");
    CHECK(lua_toboolean(L, -1) == 1);
    lua_settop(L, top);
    // and the next ordinary entry has a fresh budget
    CHECK(callGuarded(L, "local s = 0 for i = 1, 1e6 do s = s + 1 end return s", msg) == 0);
    lua_close(L);
}

void coroutinesDoNotSlowTheStop()
{
    std::printf("a runaway hiding in coroutines is stopped as fast as a plain loop (M2)\n");
    lua_State* L = newState();
    std::string msg;
    char const* hiding[] = {
        "while true do coroutine.resume(coroutine.create(function() while true do end end)) end",
        "while true do local co = coroutine.wrap(function() while true do end end) pcall(co) end",
        "local co = coroutine.create(function() while true do coroutine.yield() end end) while true do coroutine.resume(co) end",
    };
    for (char const* code : hiding) {
        auto const t0 = std::chrono::steady_clock::now();
        int const status = callGuarded(L, code, msg);
        long const ms = (long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        CHECK(status != 0);
        CHECK(msg.find("runaway: stopped after ") != std::string::npos);
        CHECK(ms < 3500); // a plain loop is ~300 ms (an ASan build ~2 s); before the fix the first took 6.6 s
        if (ms >= 3500) std::printf("  slow (%ld ms): %s\n", ms, code);
    }
    // a coroutine that works normally is not stopped, in one entry or across entries
    CHECK(callGuarded(L, "local co = coroutine.wrap(function() local s = 0 for i = 1, 1e6 do s = s + 1 end coroutine.yield(s) return 0 end) return co()", msg) == 0);
    CHECK(msg == "1000000");
    lua_close(L);
}

void debugSethookCannotSwitchTheGuardOff()
{
    std::printf("debug.sethook cannot switch the guard off (hardened)\n");
    lua_State* L = newState();
    std::string msg;
    CHECK(callGuarded(L, "debug.sethook() while true do end", msg) != 0);
    CHECK(msg.find("runaway: stopped after ") != std::string::npos || msg.find("sethook") != std::string::npos);
    CHECK(callGuarded(L, "local ok = pcall(debug.sethook) debug.sethook = nil while true do end", msg) != 0);
    CHECK(msg.find("runaway: stopped after ") != std::string::npos);
    CHECK(callGuarded(L, "return tostring(pcall(debug.sethook, function() end, 'c'))", msg) == 0);
    CHECK(msg == "false"); // it errors instead of installing a hook
    CHECK(callGuarded(L, "return tostring(type(debug.gethook))", msg) == 0); // the rest of the debug library stays
    CHECK(msg == "function");
    lua_close(L);
}

void budgetsAreGenerousAndBounded()
{
    std::printf("the normal budget is generous (>= 20 M) and still bounded (<= 150 M instructions)\n");
    CHECK(pdlua_guard_budget(0) >= 20000000L);
    CHECK(pdlua_guard_budget(0) <= 150000000L);
    CHECK(pdlua_guard_budget(1) >= 500000L);
}

} // namespace

int main()
{
    std::setvbuf(stdout, nullptr, _IOLBF, 0); // a hang still shows which case it was
    std::signal(SIGALRM, onAlarm);
    alarm(25);
    runawayLoopsAreStopped();
    errorNamesTheSpot();
    normalCodeWorksAfterARunaway();
    heavyWorkIsNotStopped();
    budgetIsPerEntry();
    nestedEntryShareTheOneBudget();
    audioEntriesGetASmallBudget();
    destructorKeepsItsOwnBudget();
    coroutinesDoNotSlowTheStop();
    debugSethookCannotSwitchTheGuardOff();
    budgetsAreGenerousAndBounded();
    if (failures != 0) {
        std::printf("lua_guard_test: %d FAILED\n", failures);
        return 1;
    }
    std::printf("lua_guard_test: OK\n");
    return 0;
}
