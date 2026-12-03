/*
 // Copyright (c) 2026 PlugData MCP Team
 // For information on usage and redistribution, and for a DISCLAIMER OF ALL
 // WARRANTIES, see the file, "LICENSE.txt," in this distribution.
*/
#pragma once

// /pd/lua_reload <canvas> <corrId> <tempId>, night 2026-12-03: PlugData's own "Reload lua object" (Source/Objects/LuaObject.h getMenuOptions: the
// `reload` message to the pdluax / pdluaxjit loaders, then pd::Interface::recreateTextObject) as a bridge verb, so manage_lua reload and rollback
// can reload ONE box of a script and keep its cables, instead of sending `reload` text through a message box.
//
// This file is the JUCE-free, Pd-free part (Tests/mcp/lua_reload_test.cpp): what the reply may claim. The handler (MCPBridge::pdLuaReload,
// MCPBridgeCmdLua.cpp) reads the facts on the message thread under the Pd lock and the verdict decides:
//   - it never says ok for a message that merely went out: the box must have been RECREATED, shown by a new Lua class (the script was loaded
//     again, pd-lua registers a fresh t_class) or by a new box (the old pointer is gone). Pd frees the old object before the new one is made, so
//     the allocator may hand the same address back: the box pointer alone is no proof, and with neither change the reply says `unproven`;
//   - the cables are counted before and after: equal = kept, anything else = `cables_lost` (the box was recreated; the cables are the problem);
//   - the tempId must still name the new box (`id_lost` otherwise).
// Reply: /pd/lua_reload/reply/<corrId> <one JSON string>, ok / reason / tempId / class / the facts (see replyJson).

#include <cstddef>
#include <cstdio>
#include <string>
#include <string_view>

namespace mcp::luareload {

struct ReloadFacts {
    bool canvasFound = false;
    bool boxFound = false;      // the tempId names a live box on that canvas
    bool isPdLua = false;       // ... and it is a pd-lua object (the editor's own test: mcpIsPdLuaObject)
    bool visible = false;       // the canvas is on screen (an object that is not shown has no rtext: Pd cannot recreate it through the editor)
    bool reloaderBound = false; // pdluax or pdluaxjit had a receiver, so the `reload` message went out
    bool recreateRan = false;   // the rename (recreate) was attempted and returned
    bool newBoxFound = false;   // a box stands where the old one was
    bool newIsPdLua = false;    // ... and it is a Lua object (an error box when the script no longer loads)
    bool classReplaced = false; // its t_class is not the old one: the script was loaded again
    bool boxReplaced = false;   // its pointer is not the old one
    int cordsBefore = 0;
    int cordsAfter = 0;
    bool idKept = false;        // the tempId resolves to the new box
};

struct ReloadVerdict {
    bool ok = false;
    std::string reason = "unknown"; // ok | no_canvas | no_box | not_lua | not_visible | recreate_failed | box_lost | class_not_created | unproven | cables_lost | id_lost
    bool recreated = false;         // proven (a new class or a new box)
    bool cablesKept = false;
};

inline ReloadVerdict verdictOf(ReloadFacts const& f)
{
    ReloadVerdict v;
    auto const refuse = [&v](char const* why) {
        v.ok = false;
        v.reason = why;
        return v;
    };
    if (!f.canvasFound) return refuse("no_canvas");
    if (!f.boxFound) return refuse("no_box");
    if (!f.isPdLua) return refuse("not_lua");
    if (!f.visible) return refuse("not_visible");
    if (!f.recreateRan) return refuse("recreate_failed");
    if (!f.newBoxFound) return refuse("box_lost");
    if (!f.newIsPdLua) return refuse("class_not_created");
    v.recreated = f.classReplaced || f.boxReplaced;
    v.cablesKept = f.cordsBefore == f.cordsAfter;
    if (!v.recreated) return refuse("unproven");
    if (!v.cablesKept) return refuse("cables_lost");
    if (!f.idKept) return refuse("id_lost");
    v.ok = true;
    v.reason = "ok";
    return v;
}

namespace detail {
inline std::string jsonString(std::string_view s)
{
    std::string out = "\"";
    for (char const ch : s) {
        auto const c = static_cast<unsigned char>(ch);
        if (ch == '"') out += "\\\"";
        else if (ch == '\\') out += "\\\\";
        else if (c < 0x20 || c == 0x7f) {
            char buf[8];
            if (ch == '\n') out += "\\n";
            else if (ch == '\r') out += "\\r";
            else if (ch == '\t') out += "\\t";
            else {
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            }
        } else out += ch;
    }
    out += '"';
    return out;
}
inline char const* b(bool v) { return v ? "true" : "false"; }
} // namespace detail

/** The reply, one JSON object: ok, reason, tempId, class, reloadSent, recreated, classReplaced, boxReplaced, cablesKept, cordsBefore, cordsAfter, idKept. */
inline std::string replyJson(std::string_view tempId, std::string_view className, ReloadFacts const& f, ReloadVerdict const& v)
{
    std::string j = "{";
    j += std::string("\"ok\":") + detail::b(v.ok);
    j += ",\"reason\":" + detail::jsonString(v.reason);
    j += ",\"tempId\":" + detail::jsonString(tempId);
    j += ",\"class\":" + detail::jsonString(className);
    j += std::string(",\"reloadSent\":") + detail::b(f.reloaderBound);
    j += std::string(",\"recreated\":") + detail::b(v.recreated);
    j += std::string(",\"classReplaced\":") + detail::b(f.classReplaced);
    j += std::string(",\"boxReplaced\":") + detail::b(f.boxReplaced);
    j += std::string(",\"cablesKept\":") + detail::b(v.cablesKept);
    j += ",\"cordsBefore\":" + std::to_string(f.cordsBefore);
    j += ",\"cordsAfter\":" + std::to_string(f.cordsAfter);
    j += std::string(",\"idKept\":") + detail::b(f.idKept);
    j += "}";
    return j;
}

/** A tempId as the bridge hands them out: 1..128 printable characters, no blank. */
inline bool tempIdOk(std::string_view id)
{
    if (id.empty() || id.size() > 128) return false;
    for (char const c : id)
        if (c <= 0x20 || c >= 0x7f) return false;
    return true;
}

} // namespace mcp::luareload
