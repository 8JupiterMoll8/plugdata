// Runaway guard for pd-lua (roadmap G1, 2026-12-03): no call from C into Lua may run forever on Pd's thread.
//
// Before this, pd-lua ran every widget callback (a message, a clock, a receive, a paint, a mouse event, the constructor, a
// file load) on Pd's thread with no limit: `while true do end` in a generated widget hung the whole PlugData and stopped the
// audio. pdlua.c now makes EVERY call from C into Lua through pdlua_guard_pcall (pd-lua patch 0004 replaces each lua_pcall).
// That puts a Lua count hook around the call:
//  - the instruction counter restarts at each OUTERMOST entry (a nested entry, Lua -> Pd -> another object's Lua, shares the
//    outer entry's budget: one entry, one budget);
//  - past the budget the hook raises the Lua error "runaway: stopped after N instructions in CLASS:KIND[ SELECTOR] (at
//    file:line)". lua_pcall returns, pd-lua's mylua_error prints it on the console against the object, PlugData goes on and
//    the object stays (she can fix or delete it);
//  - a tripped entry stays dead: the hook then fires at EVERY instruction and raises again, so a script that swallows the
//    error with its own pcall (`while true do pcall(function() while true do end end) end`) is still stopped. The trip sets
//    that count on the running thread AND on the thread of the outermost entry (a coroutine has a hook of its own in Lua
//    5.4/5.5: `while true do coroutine.resume(coroutine.create(function() while true do end end)) end` took 6.6 s, not 0.3 s,
//    while only the coroutine was at count 1);
//  - a destructor (pdlua_free) runs through pdlua_guard_pcall_isolated: its OWN fresh budget, even while the outer entry is
//    dead (Pd deleting an object while another object's method ran away: [t f f] with a runaway on one branch and a delete on
//    the other). Without it the destructor stopped at its first instruction and its clocks and receives outlived the object;
//    the outer entry's dead state is restored when it returns;
//  - pdlua_guard_harden removes debug.sethook (`debug.sethook(); while true do end` switched the guard off).
// Budgets (VM instructions; Lua 5.5 runs ~80 M/s with the hook on, ~140 M/s without):
//  - normal entries: 50 M, about 0.4 to 0.6 s. A heavy widget tick is 1 to 20 M (1e6 loop turns = ~7 M), so a normal widget
//    stays 2.5x to 50x below it;
//  - audio entries (perform): 2 M, about 15 to 25 ms. One block is ~0.0015 s of real time and a perform is 10 k to 100 k
//    instructions; pdlua_perform mutes an object whose perform tripped (until the next dsp rebuild), so a runaway costs
//    one budget, not one per block.
// Limits the hook cannot cross: a long C call (string.rep with a giant count, table.sort of a huge table) is not
// interruptible, the hook only runs between VM instructions; and the LuaJIT flavour (.pd_luajit) is left unguarded on
// purpose: compiled traces never call the hook and the flavour exists for its speed (pdlua.c: guard only if !LUA_USE_JIT).
//
// Needs lua.h and lauxlib.h included first; C and C++ clean; header-only (static); thread-local state (one entry chain per
// thread: pd-lua entries are serialised by the Pd lock, and a nested entry is always on its outermost entry's thread).
// Test: Tests/mcp/lua_guard_test.cpp (real Lua 5.5).
#pragma once

#include <limits.h>

#ifndef PDLUA_GUARD_STEP
#define PDLUA_GUARD_STEP 100000L /* VM instructions between two hook calls: the resolution of the budget */
#endif
#ifndef PDLUA_GUARD_BUDGET
#define PDLUA_GUARD_BUDGET 50000000L /* normal entry */
#endif
#ifndef PDLUA_GUARD_AUDIO_BUDGET
#define PDLUA_GUARD_AUDIO_BUDGET 2000000L /* audio entry (perform) */
#endif

#if defined(_MSC_VER)
#define PDLUA_GUARD_TLS __declspec(thread)
#else
#define PDLUA_GUARD_TLS __thread
#endif

static PDLUA_GUARD_TLS lua_State* pdlua_guard_main = 0;  /* the state of the outermost entry (a coroutine's hook is its own) */
static PDLUA_GUARD_TLS int pdlua_guard_depth = 0;        /* nesting of guarded entries on this thread */
static PDLUA_GUARD_TLS long pdlua_guard_ticks = 0;       /* hook calls of the current outermost entry */
static PDLUA_GUARD_TLS long pdlua_guard_limit_ticks = 0; /* hook calls allowed for it */
static PDLUA_GUARD_TLS int pdlua_guard_dead = 0;         /* the budget is spent: every instruction raises */
static PDLUA_GUARD_TLS int pdlua_guard_trip_flag = 0;    /* the last outermost entry was stopped */
static PDLUA_GUARD_TLS char const* pdlua_guard_cls = 0;  /* labels of the innermost entry, for the message */
static PDLUA_GUARD_TLS char const* pdlua_guard_kind = 0;
static PDLUA_GUARD_TLS char const* pdlua_guard_sel = 0;

/* The budget of one outermost entry, in VM instructions. */
static long pdlua_guard_budget(int audio)
{
    return audio ? PDLUA_GUARD_AUDIO_BUDGET : PDLUA_GUARD_BUDGET;
}

/* 1 when the last outermost entry was stopped by the guard (read it right after pdlua_guard_pcall returns, at depth 0). */
static int pdlua_guard_tripped(void)
{
    return pdlua_guard_trip_flag;
}

static void pdlua_guard_hook(lua_State* L, lua_Debug* ar);
static lua_Hook pdlua_guard_hook_fn(void) { return pdlua_guard_hook; }

/* The hook count on the thread that runs (L) and on the thread of the outermost entry: a coroutine has a hook of its own. */
static void pdlua_guard_set_count(lua_State* L, int count)
{
    lua_sethook(L, pdlua_guard_hook_fn(), LUA_MASKCOUNT, count);
    if (pdlua_guard_main && pdlua_guard_main != L)
        lua_sethook(pdlua_guard_main, pdlua_guard_hook_fn(), LUA_MASKCOUNT, count);
}

static void pdlua_guard_raise(lua_State* L, lua_Debug* ar)
{
    long const spent = pdlua_guard_ticks * PDLUA_GUARD_STEP;
    int const n = spent > INT_MAX ? INT_MAX : (int)spent;
    char const* const cls = pdlua_guard_cls ? pdlua_guard_cls : "?";
    char const* const kind = pdlua_guard_kind ? pdlua_guard_kind : "?";
    char const* const sep = pdlua_guard_sel ? " " : "";
    char const* const sel = pdlua_guard_sel ? pdlua_guard_sel : "";
    lua_getinfo(L, "Sl", ar);
    if (ar->currentline >= 0)
        lua_pushfstring(L, "runaway: stopped after %d instructions in %s:%s%s%s (at %s:%d)", n, cls, kind, sep, sel, ar->short_src, ar->currentline);
    else
        lua_pushfstring(L, "runaway: stopped after %d instructions in %s:%s%s%s", n, cls, kind, sep, sel);
    lua_error(L); /* does not return */
}

static void pdlua_guard_hook(lua_State* L, lua_Debug* ar)
{
    if (pdlua_guard_depth <= 0)
        return; /* none of our entries is running (setup code, a finalizer): nothing to limit */
    if (!pdlua_guard_dead) {
        if (++pdlua_guard_ticks < pdlua_guard_limit_ticks)
            return;
        pdlua_guard_dead = 1;
        pdlua_guard_trip_flag = 1;
        pdlua_guard_set_count(L, 1); /* from now on the hook fires at every instruction, on every thread of the entry */
    }
    pdlua_guard_raise(L, ar);
}

/* Drop-in for lua_pcall (no message handler) at every place where C calls into Lua.
   audio: 1 for the audio thread's perform, 0 otherwise. cls: the object's class name (may be NULL); kind: what this entry is
   ("dispatcher", "perform", ...); sel: the message selector or NULL. All three are only read when an error is raised. */
static int pdlua_guard_pcall(lua_State* L, int nargs, int nresults, int audio, char const* cls, char const* kind, char const* sel)
{
    int status;
    char const* const saveCls = pdlua_guard_cls;
    char const* const saveKind = pdlua_guard_kind;
    char const* const saveSel = pdlua_guard_sel;
    pdlua_guard_cls = cls;
    pdlua_guard_kind = kind;
    pdlua_guard_sel = sel;
    if (pdlua_guard_depth == 0) {
        /* outermost entry: a fresh budget; (re)arm the hook (so coroutines created during this entry inherit it) */
        pdlua_guard_main = L;
        pdlua_guard_ticks = 0;
        pdlua_guard_dead = 0;
        pdlua_guard_trip_flag = 0;
        pdlua_guard_limit_ticks = (pdlua_guard_budget(audio) + PDLUA_GUARD_STEP - 1) / PDLUA_GUARD_STEP;
        pdlua_guard_set_count(L, (int)PDLUA_GUARD_STEP);
    } else if (pdlua_guard_dead) {
        pdlua_guard_set_count(L, 1); /* a nested entry of a dead one stays at every instruction */
    }
    ++pdlua_guard_depth;
    status = lua_pcall(L, nargs, nresults, 0);
    --pdlua_guard_depth;
    if (pdlua_guard_depth == 0) {
        if (pdlua_guard_dead)
            pdlua_guard_set_count(L, (int)PDLUA_GUARD_STEP); /* between entries the hook is idle again */
        pdlua_guard_main = 0;
    }
    pdlua_guard_cls = saveCls;
    pdlua_guard_kind = saveKind;
    pdlua_guard_sel = saveSel;
    return status;
}

/* pdlua_guard_pcall for a destructor: when it runs INSIDE an entry (Pd deletes an object while some object's method is on the
   stack) it gets its own fresh budget, even if that entry is dead, and the outer entry's state (budget, dead, trip flag, hook
   count) is restored when it returns. At depth 0 it is an ordinary entry. */
static int pdlua_guard_pcall_isolated(lua_State* L, int nargs, int nresults, char const* cls, char const* kind, char const* sel)
{
    int status;
    long saveTicks, saveLimit;
    int saveDead, saveTrip;
    char const* saveCls;
    char const* saveKind;
    char const* saveSel;
    if (pdlua_guard_depth == 0)
        return pdlua_guard_pcall(L, nargs, nresults, 0, cls, kind, sel);
    saveTicks = pdlua_guard_ticks;
    saveLimit = pdlua_guard_limit_ticks;
    saveDead = pdlua_guard_dead;
    saveTrip = pdlua_guard_trip_flag;
    saveCls = pdlua_guard_cls;
    saveKind = pdlua_guard_kind;
    saveSel = pdlua_guard_sel;
    pdlua_guard_cls = cls;
    pdlua_guard_kind = kind;
    pdlua_guard_sel = sel;
    pdlua_guard_ticks = 0;
    pdlua_guard_dead = 0;
    pdlua_guard_limit_ticks = (pdlua_guard_budget(0) + PDLUA_GUARD_STEP - 1) / PDLUA_GUARD_STEP;
    pdlua_guard_set_count(L, (int)PDLUA_GUARD_STEP);
    ++pdlua_guard_depth;
    status = lua_pcall(L, nargs, nresults, 0);
    --pdlua_guard_depth;
    pdlua_guard_ticks = saveTicks;
    pdlua_guard_limit_ticks = saveLimit;
    pdlua_guard_dead = saveDead;
    pdlua_guard_trip_flag = saveTrip; /* a destructor that ran away is not the outer entry's trip (perform must not mute for it) */
    pdlua_guard_cls = saveCls;
    pdlua_guard_kind = saveKind;
    pdlua_guard_sel = saveSel;
    pdlua_guard_set_count(L, saveDead ? 1 : (int)PDLUA_GUARD_STEP);
    return status;
}

/* debug.sethook would switch the guard off (`debug.sethook(); while true do end`): the pd-lua Lua state gets a version that
   raises. Call it right after the standard libraries are opened. The rest of the debug library stays. */
static int pdlua_guard_sethook_disabled(lua_State* L)
{
    return luaL_error(L, "debug.sethook is disabled in pd-lua (the runaway guard owns the hook)");
}

static void pdlua_guard_harden(lua_State* L)
{
    lua_getglobal(L, "debug");
    if (lua_istable(L, -1)) {
        lua_pushcfunction(L, pdlua_guard_sethook_disabled);
        lua_setfield(L, -2, "sethook");
    }
    lua_pop(L, 1);
}
