/*
 // Copyright (c) 2026 PlugData MCP Team
 // For information on usage and redistribution, and for a DISCLAIMER OF ALL
 // WARRANTIES, see the file, "LICENSE.txt," in this distribution.
*/
#pragma once

// /pd/lua_layers <corrId> <tempId> [canvas], 2026-12-06 (widget x-ray, mcp-server docs/plans/WIDGET-XRAY.md, step 5 / C1): what the HOST holds of one
// pd-lua box's drawing. A pd-lua widget paints in Lua (layers 1..3), the commands travel to LuaObject (Source/Objects/LuaObject.h), which keeps one
// buffer of the frame that is being painted and one finished frame per layer and draws the finished frames in render(). When a widget "paints but
// shows nothing", the answer is on this side: no commands for layer 1, layer 1 drawn after the layers above it, a half frame that never ended, a
// box that is not shown (a background tab). The Lua side cannot see any of that.
//
// This file is the JUCE-free, Pd-free seam (Tests/mcp/lua_layers_test.cpp): the facts the accessor LuaObject::mcpLayersOf collects, what the reply
// may claim, and the JSON. The handler (MCPBridge::pdLuaLayers, MCPBridgeCmdFacts.cpp) resolves the box under the Pd lock on the message thread and
// asks `mcp::luaLayersOf` (defined at the end of LuaObject.h, MCP-CARRIED(lua-xray)); nothing is guessed:
//   - no canvas, no box, not a pd-lua box, or no GUI view that holds the box (a headless run, a canvas no editor shows): a refusal with its reason,
//     never an empty list (an empty list would read as "the host drew nothing");
//   - `commands` = what the LAST FINISHED frame of that layer holds (the one render() draws), `order` = its place in the walk of render() (0 first;
//     -1 = no finished frame yet), `ageMs` = ms since that layer's last lua_end_paint (-1 = never), `pending` = a frame that began and has not ended
//     (the paint buffer is not empty; `pendingCommands` = the drawing commands in it: an error mid-paint leaves one);
//   - commands are DRAWING commands: the lua_start_paint / lua_end_paint marks every frame carries are not counted, so a frame that paints
//     nothing holds 0;
//   - `shown` = a view of the box is on screen (JUCE isShowing): false in a background tab.
// Reply: /pd/lua_layers/reply/<corrId> <one JSON string>.

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

#include "McpLuaReload.h" // tempIdOk and the JSON string escape: one rule for a box's tempId on the wire

namespace mcp::lualayers {

/** What LuaObject holds for one layer, as the accessor read it (Pd lock and frameSwapLock held while it did). */
struct LayerState {
    int layer = 0;
    int frameCommands = 0;  // DRAWING commands of the last finished frame (currentFrame[layer]: what render() draws; the start / end marks are not counted)
    int frameOrder = -1;    // its place among the frames render() walks, 0 first; -1 = this layer has no finished frame
    bool bufferOpen = false; // the paint buffer (guiCommandBuffer[layer]) is not empty: a frame began (lua_start_paint) and has not ended
    int bufferCommands = 0; // the drawing commands waiting in it (the start / end marks are not counted)
    double lastEndMs = 0.0; // the millisecond counter at the layer's last lua_end_paint; 0 = it never ended one
};

/** Everything the accessor read of one box. */
struct ViewRead {
    int views = 0;      // how many LuaObject views hold the box (0 = no GUI object: a headless run, or no editor shows its canvas)
    bool shown = false; // one of them is on screen
    double nowMs = 0.0; // the same counter as lastEndMs, read in the same call
    std::vector<LayerState> layers;
};

/** What is known before the accessor is asked. */
struct Facts {
    bool canvasFound = false;
    bool boxFound = false; // the tempId names a live box on that canvas
    bool isPdLua = false;  // ... and it is a pd-lua object
};

/** nullptr = the facts allow an answer; else the reason of the refusal (no_canvas | no_box | not_lua | no_view). */
inline char const* refusalOf(Facts const& f, ViewRead const& v)
{
    if (!f.canvasFound) return "no_canvas";
    if (!f.boxFound) return "no_box";
    if (!f.isPdLua) return "not_lua";
    if (v.views <= 0) return "no_view";
    return nullptr;
}

/** The words of a refusal, for the `error` field the server shows. */
inline char const* errorOf(char const* reason)
{
    std::string_view const r(reason);
    if (r == "no_canvas") return "no such canvas";
    if (r == "no_box") return "no such box on that canvas";
    if (r == "not_lua") return "that box is not a pd-lua object";
    if (r == "no_view") return "the host has no drawing view for this box (no editor shows its canvas, or it is not a graphical Lua object)";
    return "refused";
}

/** One row of the reply. */
struct Row {
    int layer = 0;
    int commands = 0;
    int order = -1;
    long long ageMs = -1;
    bool pending = false;
    int pendingCommands = 0;
};

constexpr std::size_t kMaxRows = 8;

/** The rows, one per layer the box has a frame or a half frame for, layer ascending, at most `kMaxRows`. */
inline std::vector<Row> rowsOf(ViewRead const& v)
{
    std::vector<Row> rows;
    for (auto const& s : v.layers) {
        Row r;
        r.layer = s.layer;
        r.commands = s.frameCommands;
        r.order = s.frameOrder;
        r.ageMs = s.lastEndMs > 0.0 ? std::max(0LL, std::llround(v.nowMs - s.lastEndMs)) : -1LL;
        r.pending = s.bufferOpen;
        r.pendingCommands = s.bufferCommands;
        rows.push_back(r);
    }
    std::sort(rows.begin(), rows.end(), [](Row const& a, Row const& b) { return a.layer < b.layer; });
    if (rows.size() > kMaxRows) rows.resize(kMaxRows);
    return rows;
}

inline char const* b(bool v) { return v ? "true" : "false"; }

/** The reply of an answered read: ok, tempId, class, shown, views, layers [{layer, commands, order, ageMs, pending, pendingCommands}]. */
inline std::string replyJson(std::string_view tempId, std::string_view className, ViewRead const& v)
{
    using luareload::detail::jsonString;
    std::string j = "{\"ok\":true";
    j += ",\"tempId\":" + jsonString(tempId);
    j += ",\"class\":" + jsonString(className);
    j += std::string(",\"shown\":") + b(v.shown);
    j += ",\"views\":" + std::to_string(v.views);
    j += ",\"layers\":[";
    bool first = true;
    for (auto const& r : rowsOf(v)) {
        if (!first) j += ",";
        first = false;
        j += "{\"layer\":" + std::to_string(r.layer);
        j += ",\"commands\":" + std::to_string(r.commands);
        j += ",\"order\":" + std::to_string(r.order);
        j += ",\"ageMs\":" + std::to_string(r.ageMs);
        j += std::string(",\"pending\":") + b(r.pending);
        j += ",\"pendingCommands\":" + std::to_string(r.pendingCommands);
        j += "}";
    }
    j += "]}";
    return j;
}

/** The reply of a refused read: ok false, reason, error (the server shows `error`), tempId. */
inline std::string refusalJson(std::string_view tempId, char const* reason)
{
    using luareload::detail::jsonString;
    return std::string("{\"ok\":false,\"reason\":") + jsonString(reason) + ",\"error\":" + jsonString(errorOf(reason)) + ",\"tempId\":" + jsonString(tempId) + "}";
}

/** The reply for these facts: the refusal, or the answer. */
inline std::string replyFor(Facts const& f, ViewRead const& v, std::string_view tempId, std::string_view className)
{
    if (char const* why = refusalOf(f, v)) return refusalJson(tempId, why);
    return replyJson(tempId, className, v);
}

/** A canvas name as the wire carries it: `main`, a patch key or a path (blanks and non-ASCII letters allowed): 1..1024 bytes, no control character. Whether it names a canvas is the bridge's to say. */
inline bool canvasNameOk(std::string_view name)
{
    if (name.empty() || name.size() > 1024) return false;
    for (char const c : name)
        if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) == 0x7f) return false;
    return true;
}

} // namespace mcp::lualayers

namespace mcp {

/**
 * The host's layers of the pd-lua box at `pdlua` (the t_object address of the box; Pd lock held). Defined at the end of Source/Objects/LuaObject.h
 * (MCP-CARRIED(lua-xray)), the only place that sees LuaObject's buffers. Fills `out` and returns true when a LuaObject view holds the box,
 * false (out.views == 0) when none does. Message thread.
 */
bool luaLayersOf(void const* pdlua, lualayers::ViewRead& out);

} // namespace mcp
