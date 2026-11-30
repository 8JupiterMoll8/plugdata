/*
 // Copyright (c) 2026 PlugData MCP Team
 // For information on usage and redistribution, and for a DISCLAIMER OF ALL
 // WARRANTIES, see the file, "LICENSE.txt," in this distribution.
*/

// The toy box's drag (plan faces-like-midi5 M1): a spell card pulled out of the Copilot panel (Source/Sidebar/CopilotToyBox.h) onto a
// canvas. The card component keeps the mouse (JUCE gives the drags to the component that was pressed), so no upstream hook is needed:
// it calls these with the pointer's screen position. Implemented in Source/Mcp/CanvasMcpPlay.cpp, next to the widgets' thing drag whose
// ghost, yellow ring and `ai-drop` delivery it shares. Message thread.
//
//   toyDragMove    the card follows the pointer: the first call starts the drag (the ghost `spell <name>`), every call moves it and rings
//                  the ai.* widget under it.
//   toyDragDrop    the release (McpToyBox.h dropOn): on an ai.* widget = `drop <widget> spell <name> <x> <y> 70b0c5` on `ai-drop` (the widget
//                  that takes it answers `took`; the card stays in the box either way); on a Pd box or inside the selection's frame = the
//                  selection pill opens there with the spell chip; anywhere else nothing. True when a widget took it or a pill opened.
//   toyDragCancel  forget a drag (the panel went away mid-drag); nothing is delivered.

#pragma once

#include "Mcp/McpThingDrag.h"

#include <juce_gui_basics/juce_gui_basics.h>

class PluginProcessor;

namespace mcp {

void toyDragMove(PluginProcessor& processor, drag::Start const& start, juce::Point<int> screen);
bool toyDragDrop(PluginProcessor& processor, juce::Point<int> screen);
void toyDragCancel();

} // namespace mcp
