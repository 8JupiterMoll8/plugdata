/*
 // Copyright (c) 2026 PlugData MCP Team
 // For information on usage and redistribution, and for a DISCLAIMER OF ALL
 // WARRANTIES, see the file, "LICENSE.txt," in this distribution.
*/
#pragma once

// The AI cord (fork night B, 2026-11-29; docs/research/ai-wires-2026-11-28.md, picture v45): the convention of night 3 says an
// ai.* object's LAST inlet is its AI in and its LAST outlet its AI out; what travels there are ideas (phrases, potions, tags).
// PlugData draws a cord leaving an AI out in Alphi's blue, the way it draws a Gem cord by its gemlist outlet, and the AI in/out
// ports in the same blue. Only the drawing changes: the patch file stays a plain Pd `connect`. JUCE-free; tested by
// Tests/mcp/ai_cord_test.cpp. The paint side is CanvasMcpLayer::aiCordColour / aiPortColour.

#include "McpAiStyle.h"

#include <string_view>

namespace mcp {

/** An ai.* object: its class or abstraction name (after any library path) starts with "ai." or "ai-" and has more after it. */
inline bool isAiObjectType(std::string_view type)
{
    auto const slash = type.find_last_of('/');
    if (slash != std::string_view::npos) type.remove_prefix(slash + 1);
    if (type.size() < 4) return false;
    return type[0] == 'a' && type[1] == 'i' && (type[2] == '.' || type[2] == '-');
}

/** Is iolet `index` of `count` (inlets or outlets) the AI one: the last iolet of an ai.* object. */
inline bool isAiIolet(std::string_view type, int index, int count)
{
    return count > 0 && index == count - 1 && isAiObjectType(type);
}

/** Is a canvas background of this brightness (0..1) dark? */
inline bool canvasIsDark(float brightness) { return brightness < 0.5f; }

/** The AI cord's blue: aiBlue on a light canvas, lifted (#5B86F0, AI-OVERLAY-LOOK.md tokens) on a dark one. */
inline AiRgba aiCordBlue(bool darkCanvas)
{
    return darkCanvas ? AiRgba { 0x5B, 0x86, 0xF0, 255 } : aiBlue;
}

} // namespace mcp
