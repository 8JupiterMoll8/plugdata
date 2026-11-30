/*
 // Copyright (c) 2026 PlugData MCP Team
 // For information on usage and redistribution, and for a DISCLAIMER OF ALL
 // WARRANTIES, see the file, "LICENSE.txt," in this distribution.
*/

// Fork night C (2026-11-30): the seam between a pd-lua box's mouse (LuaObject, upstream Source/Objects/LuaObject.h, MCP-HOOK(playMode))
// and the MCP layer. Implemented in Source/Mcp/CanvasMcpPlay.cpp. Message thread.
//
//   luaMouse      first line of LuaObject::mouseDown / mouseDrag / mouseUp / mouseMove. True = the event is the MCP layer's and the widget
//                 does not get it. It is true only for: a press in an ai.* widget's title strip while Play holds (the strip moves the box;
//                 a press without a move is handed to the widget as a click at the release), and the drags of a THING the widget handed
//                 over (`ai-drag start`, McpThingDrag.h). Without an MCP host, or for any other pd-lua box, it is false: nothing changes.
//   armThingDrag  the bridge's pump hands over a widget's `ai-drag start`: true = the widget at that address holds the mouse now and the
//                 drag is on (the ghost follows the pointer, the drop is said at the release). False = nobody holds it (the bridge then
//                 tells the source `dragged ... none`).

#pragma once

#include "Mcp/McpThingDrag.h"

namespace juce {
class MouseEvent;
}
class ObjectBase;
class PluginProcessor;

namespace mcp {

enum class LuaMouse { Down, Drag, Up, Move };

bool luaMouse(LuaMouse kind, ObjectBase& box, juce::MouseEvent const& e);
bool armThingDrag(PluginProcessor& processor, drag::Start const& start);

} // namespace mcp
