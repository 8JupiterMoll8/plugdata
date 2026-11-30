/*
 // Copyright (c) 2026 PlugData MCP Team
 // For information on usage and redistribution, and for a DISCLAIMER OF ALL
 // WARRANTIES, see the file, "LICENSE.txt," in this distribution.
*/

// Fork night C (2026-11-30): PLAY MODE and the THING DRAG, the GUI half. The rules and the numbers: Source/Mcp/McpPlayMode.h (Play) and
// Source/Mcp/McpThingDrag.h (the drag; the Lua side is docs/mcp-bridge/THING-DRAG.md). Message thread only.
//
//  - The Play badge (bottom-left of a canvas in Run): a click turns Play off / on (on by default, this run of PlugData only).
//  - The Shift band on the glass (playMouseDown/Drag/Up, first in the layer's mouse hooks): selects the boxes it touches, the canvas stays
//    locked, the selection pill opens there with the cursor in it (updateSelectionPill lets the pill show on a locked canvas for exactly
//    this selection: mcpPlaySelect). Esc / a send / an empty click away: the selection goes, Run is as it was.
//  - An ai.* widget's title strip (mcp::luaMouse, the hook first in LuaObject's mouse methods): drag = the box moves (a widget inside a
//    graph-on-parent wrapper moves the wrapper), one undo step "Move"; a press without a move reaches the widget as a click at the release.
//  - A widget's thing (`ai-drag start`, armed by mcp::armThingDrag from the bridge's pump): the widget gets no more mouse_drag, a ghost card
//    follows the pointer, the ai.* widget under it gets a yellow ring; at the release the bridge says `drop` / `dragged` on `ai-drop`
//    (MCPBridge::deliverThingDrop), then the widget gets its own mouse_up as usual.
//  - The toy box's card (McpToyDrag.h, plan faces-like-midi5 M1): the same ghost and ring, started by the Copilot panel's card (no pd-lua box
//    holds the mouse: `press.toy`); at the release a widget hears `drop ... spell <name> ... 70b0c5`, a Pd box or the selection gets the pill
//    with the spell chip (CanvasMcpLayer::openSpellPill).

#include <cmath>
#include <cstring>
#include <optional>
#include <juce_gui_basics/juce_gui_basics.h>
#include "Utility/Config.h"
#include "Utility/Fonts.h"
#include "Utility/NVGTextShim.h"

#include "Mcp/CanvasMcpLayer.h"
#include "Mcp/CanvasMcpAiDraw.h"
#include "Mcp/McpLuaMouse.h"
#include "Mcp/McpPlayMode.h"
#include "Mcp/McpThingDrag.h"
#include "Mcp/McpToyBox.h"
#include "Mcp/McpToyDrag.h"
#include "Canvas.h"
#include "Object.h"
#include "Connection.h"
#include "CanvasViewport.h"
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "Objects/ObjectBase.h"
#include "Pd/MCPBridge.h"
#include "Mcp/McpHost.h"

namespace {

using SafeBox = juce::Component::SafePointer<ObjectBase>;

// One mouse, one press: the pd-lua box that holds it, and what the MCP layer does with it.
struct PlayPress {
    SafeBox box;               // the pd-lua box the press went to
    std::uint64_t ptr = 0;     // its pd object (compared with a start's source, never dereferenced)
    juce::Point<int> screenAt; // the pointer, last seen (screen px)

    // The title strip (Play): the box that moves (the outermost: a widget in a GOP wrapper moves the wrapper) and the press, kept to hand it
    // to the widget at a release without a move.
    mcp::play::HandleGesture handle;
    juce::Component::SafePointer<Object> moving;
    juce::Point<int> moveFrom;
    std::optional<juce::MouseEvent> pressEvent;

    // The thing (ai-drag start).
    bool armed = false;
    mcp::drag::Start start;
    char label[mcp::drag::kKindChars + mcp::drag::kSymChars + 4] = {};
    juce::Component::SafePointer<Canvas> ghostCanvas; // the canvas the ghost is drawn on (the one under the pointer, else the source's)
    juce::Point<float> ghostAt;                       // the pointer in ghostCanvas's coordinates
    SafeBox hover;                                    // the ai.* widget under the pointer
    bool toy = false;                                 // the thing is a card of the toy box (no box holds the mouse: the panel's card does)
};

PlayPress press;
bool replaying = false; // handing a held press to the widget: the hook lets it through
bool playOn = true;     // the Play switch (the badge); this run of PlugData only
juce::Component::SafePointer<juce::Component> handCursorOn;

bool isAiBox(Object const* o)
{
    return o && mcp::play::isAiWidgetClass(o->getType(false).data());
}

std::uint64_t addressOf(ObjectBase const* b)
{
    if (!b || !b->object) return 0;
    return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(b->object->getPointer()));
}

// The box the canvas the artist sees holds: a widget drawn inside a graph-on-parent wrapper is the wrapper's box on the outer canvas.
Object* outermostObject(Object* o)
{
    for (int depth = 0; o && o->cnv && o->cnv->isGraph && depth < 16; ++depth) {
        auto* parent = o->cnv->findParentComponentOfClass<Object>();
        if (!parent) break;
        o = parent;
    }
    return o;
}

Canvas* outermostCanvas(Canvas* c)
{
    for (int depth = 0; c && c->isGraph && depth < 16; ++depth) {
        auto* parent = c->findParentComponentOfClass<Object>();
        if (!parent || !parent->cnv) break;
        c = parent->cnv;
    }
    return c;
}

// The ai.* widget at a screen point: the deepest component there, up to the first ai.* box (in Run a pd-lua box takes the mouse itself; in
// Edit its Object does). When something else lies on top (the docked pill over a widget's talk line), the boxes of the canvas there are
// looked through, the top-most first.
ObjectBase* aiWidgetAt(juce::Point<int> screen, Canvas*& under)
{
    under = nullptr;
    auto* hit = juce::Desktop::getInstance().findComponentAt(screen);
    if (!hit) return nullptr;
    for (auto* c = hit; c; c = c->getParentComponent()) {
        if (auto* ob = dynamic_cast<ObjectBase*>(c); ob && isAiBox(ob->object))
            return ob;
        if (auto* o = dynamic_cast<Object*>(c); o && o->gui && isAiBox(o))
            return o->gui.get();
        if (auto* cnv = dynamic_cast<Canvas*>(c)) {
            if (!cnv->isGraph) {
                under = cnv;
                break;
            }
        }
    }
    if (!under) under = hit->findParentComponentOfClass<Canvas>();
    under = outermostCanvas(under);
    if (!under) return nullptr;
    for (int i = static_cast<int>(under->objects.size()) - 1; i >= 0; --i) {
        auto* o = under->objects[i];
        if (!o || !o->gui || !isAiBox(o)) continue;
        if (o->gui->getScreenBounds().contains(screen)) return o->gui.get();
    }
    return nullptr;
}

juce::Rectangle<float> ghostRectAt(juce::Point<float> p, char const* label)
{
    float const w = 30.0f + 7.0f * static_cast<float>(std::strlen(label));
    return { p.x + 10.0f, p.y + 8.0f, w, 24.0f };
}

juce::Rectangle<float> hoverRectOn(Canvas& c, ObjectBase* b)
{
    if (!b) return {};
    return c.getLocalArea(nullptr, b->getScreenBounds()).toFloat().expanded(4.0f);
}

void repaintGhost()
{
    if (auto* c = press.ghostCanvas.getComponent()) {
        auto area = ghostRectAt(press.ghostAt, press.label);
        if (auto* h = press.hover.getComponent())
            area = area.getUnion(hoverRectOn(*c, h));
        c->getMcpLayer().repaintPlayArea(area);
    }
}

void endThing()
{
    repaintGhost();
    press.armed = false;
    press.toy = false;
    press.ghostCanvas = nullptr;
    press.hover = nullptr;
    press.label[0] = 0;
}

void followThing(juce::Point<int> screen)
{
    repaintGhost(); // the old place
    Canvas* under = nullptr;
    auto* target = aiWidgetAt(screen, under);
    press.hover = target;
    // over a widget aiWidgetAt leaves `under` empty: the ghost is drawn on the widget's canvas (a toy drag has no source box to fall back on)
    Canvas* drawOn = under ? under : target ? outermostCanvas(target->cnv) : (press.box ? outermostCanvas(press.box->cnv) : nullptr);
    press.ghostCanvas = drawOn;
    if (drawOn) press.ghostAt = drawOn->getLocalPoint(nullptr, screen.toFloat());
    repaintGhost(); // the new one
}

// The title strip's release after a move: one undo step "Move" (the box is already where she put it on screen).
void commitMove(Object& o, int dx, int dy)
{
    if (dx == 0 && dy == 0) {
        o.setTopLeftPosition(press.moveFrom);
        return;
    }
    auto* c = o.cnv;
    auto* g = o.getPointer();
    if (!c || !g || !c->pd) return;
    SmallArray<t_gobj*> objects;
    objects.add(g);
    c->pd->lockAudioThread();
    if (auto patch = c->patch.getPointer(); patch && patch->gl_editor) { // moveObjects reads the canvas's editor (its selection)
        c->patch.startUndoSequence("Move");
        c->patch.moveObjects(objects, dx, dy);
        c->patch.endUndoSequence("Move");
    }
    c->pd->unlockAudioThread();
    for (auto* connection : o.getConnections())
        connection->pushPathState(true);
    if (c->editor) c->editor->updateCommandStatus();
}

// Play exists with Alphi: only while this PlugData's MCP bridge serves (review M4: a plain PlugData session keeps its Run as it was).
bool bridgeServes(Canvas const* c)
{
    if (!c || !c->pd || !c->pd->getMcp()) return false;
    auto* bridge = c->pd->getMcp()->getMCPBridge();
    return bridge && bridge->isRunning();
}

bool playHoldsOn(Canvas const* c)
{
    return c && mcp::play::active(playOn, getValue<bool>(c->locked), getValue<bool>(c->presentationMode), c->isGraph) && bridgeServes(c);
}

// Dashes as segments (a NanoVG dashed stroke does not show on a rect in this fork: night A's lesson).
void dashedRect(NVGcontext* nvg, juce::Rectangle<float> r, float dash, float gap)
{
    nanovg::nvgBeginPath(nvg);
    auto side = [&](float x0, float y0, float x1, float y1) {
        float const len = std::hypot(x1 - x0, y1 - y0);
        if (len <= 0.0f) return;
        float const ux = (x1 - x0) / len, uy = (y1 - y0) / len;
        for (float t = 0.0f; t < len; t += dash + gap) {
            float const e = std::min(len, t + dash);
            nanovg::nvgMoveTo(nvg, x0 + ux * t, y0 + uy * t);
            nanovg::nvgLineTo(nvg, x0 + ux * e, y0 + uy * e);
        }
    };
    side(r.getX(), r.getY(), r.getRight(), r.getY());
    side(r.getRight(), r.getY(), r.getRight(), r.getBottom());
    side(r.getRight(), r.getBottom(), r.getX(), r.getBottom());
    side(r.getX(), r.getBottom(), r.getX(), r.getY());
}

} // namespace

// ── The hook in LuaObject (MCP-HOOK(playMode)) ──────────────────────────────────────────────────────────────────────────────────────
bool mcp::luaMouse(LuaMouse kind, ObjectBase& box, juce::MouseEvent const& e)
{
    if (replaying || !box.object || !box.cnv || !box.pd || !box.pd->getMcp())
        return false;

    switch (kind) {
    case LuaMouse::Move: {
        auto* outer = outermostObject(box.object);
        bool const want = outer && playHoldsOn(outer->cnv) && isAiBox(box.object) && mcp::play::inHandle(e.position.y, static_cast<float>(box.getHeight()));
        bool const has = handCursorOn.getComponent() == &box;
        if (want != has) {
            box.setMouseCursor(want ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::NormalCursor);
            handCursorOn = want ? &box : nullptr;
        }
        return false; // the widget still hears its mouse_move
    }

    case LuaMouse::Down: {
        if (press.armed) endThing(); // a press that never saw its release (focus lost mid-drag): forget it
        press.box = &box;
        press.ptr = addressOf(&box);
        press.screenAt = e.getScreenPosition();
        press.pressEvent.reset();
        press.moving = nullptr;
        auto* outer = outermostObject(box.object);
        bool const take = e.mods.isLeftButtonDown() && !e.mods.isAnyModifierKeyDown() && outer && playHoldsOn(outer->cnv) && isAiBox(box.object)
            && mcp::play::inHandle(e.position.y, static_cast<float>(box.getHeight()));
        auto const at = outer && outer->cnv ? outer->cnv->getLocalPoint(nullptr, e.getScreenPosition().toFloat()) : juce::Point<float>();
        if (!press.handle.down(take, at.x, at.y))
            return false;
        press.moving = outer;
        press.moveFrom = outer->getPosition();
        press.pressEvent.emplace(e);
        return true;
    }

    case LuaMouse::Drag: {
        press.screenAt = e.getScreenPosition();
        if (press.handle.holding()) {
            auto* o = press.moving.getComponent();
            if (!o || !o->cnv) {
                press.handle.cancel();
                return true;
            }
            auto const at = o->cnv->getLocalPoint(nullptr, e.getScreenPosition().toFloat());
            if (press.handle.drag(at.x, at.y) == mcp::play::HandleStep::Move) {
                o->setTopLeftPosition(press.moveFrom + juce::Point<int>(juce::roundToInt(press.handle.offsetX()), juce::roundToInt(press.handle.offsetY())));
            }
            return true;
        }
        if (press.armed && press.box.getComponent() == &box) {
            followThing(press.screenAt);
            return true; // the widget handed the thing over: no more mouse_drag for it
        }
        return false;
    }

    case LuaMouse::Up: {
        press.screenAt = e.getScreenPosition();
        if (press.handle.holding()) {
            auto* o = press.moving.getComponent();
            auto const at = o && o->cnv ? o->cnv->getLocalPoint(nullptr, e.getScreenPosition().toFloat()) : juce::Point<float>();
            auto const step = press.handle.up(at.x, at.y);
            if (step == mcp::play::HandleStep::Click && press.pressEvent && press.box.getComponent() == &box) {
                // the press was a click: the widget gets it now, press then release (a button in the strip still works)
                auto const down = *press.pressEvent;
                replaying = true;
                box.mouseDown(down);
                box.mouseUp(e);
                replaying = false;
            } else if (step == mcp::play::HandleStep::Commit && o) {
                commitMove(*o, juce::roundToInt(press.handle.offsetX()), juce::roundToInt(press.handle.offsetY()));
            }
            press.pressEvent.reset();
            press.moving = nullptr;
            press.box = nullptr;
            press.ptr = 0;
            return true;
        }
        if (press.armed && press.box.getComponent() == &box) {
            Canvas* under = nullptr;
            auto* target = aiWidgetAt(press.screenAt, under);
            auto const local = target ? target->getLocalPoint(nullptr, press.screenAt.toFloat()) : juce::Point<float>();
            auto const start = press.start;
            endThing();
            press.box = nullptr;
            press.ptr = 0;
            SafeBox self(&box);
            if (auto* bridge = box.pd->getMcp()->getMCPBridge())
                bridge->deliverThingDrop(start, addressOf(target), local.x, local.y);
            return self.getComponent() == nullptr; // the box went away in a handler: LuaObject::mouseUp must not touch it; else its own mouse_up, as usual
        }
        press.box = nullptr;
        press.ptr = 0;
        return false;
    }
    }
    return false;
}

// ── The bridge's pump hands a widget's `ai-drag start` over (McpGuiHost::startThingDrag) ─────────────────────────────────────────────
bool mcp::armThingDrag(PluginProcessor& processor, drag::Start const& start)
{
    auto* box = press.box.getComponent();
    if (!box || box->pd != &processor || press.ptr == 0 || press.ptr != start.source) return false;
    if (press.handle.holding() || press.armed) return false;
    if (!juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown()) return false; // let go before the start arrived
    press.armed = true;
    press.start = start;
    drag::ghostLabel(start, press.label, sizeof(press.label));
    followThing(press.screenAt);
    return true;
}

// ── The toy box's drag (McpToyDrag.h): the Copilot panel's card holds the mouse and reports the pointer ─────────────────────────────────
void mcp::toyDragMove(PluginProcessor& processor, drag::Start const& start, juce::Point<int> screen)
{
    juce::ignoreUnused(processor);
    if (!press.armed || !press.toy) {
        if (press.handle.holding()) return; // (one mouse: a strip move cannot run now; never two drags)
        if (press.armed) endThing();
        press.box = nullptr;
        press.ptr = 0;
        press.armed = true;
        press.toy = true;
        press.start = start;
        drag::ghostLabel(start, press.label, sizeof(press.label));
    }
    press.screenAt = screen;
    followThing(screen);
}

bool mcp::toyDragDrop(PluginProcessor& processor, juce::Point<int> screen)
{
    if (!press.armed || !press.toy) return false;
    press.screenAt = screen;
    Canvas* under = nullptr;
    auto* target = aiWidgetAt(screen, under);
    auto const start = press.start;
    endThing();
    if (target) {
        if (target->pd != &processor || !processor.getMcp()) return false;
        auto* bridge = processor.getMcp()->getMCPBridge();
        if (!bridge) return false;
        auto const local = target->getLocalPoint(nullptr, screen.toFloat());
        return bridge->deliverThingDrop(start, addressOf(target), local.x, local.y); // the card stays in the box: nothing comes back to it
    }
    if (!under || under->pd != &processor || start.id.isFloat) return false;
    return under->getMcpLayer().openSpellPill(juce::String::fromUTF8(start.id.sym), screen);
}

void mcp::toyDragCancel()
{
    if (press.armed && press.toy) endThing();
}

// A card let go on this canvas, not on a widget (McpToyBox.h dropOn): a box or the selection's frame opens the pill with the spell chip.
bool CanvasMcpLayer::openSpellPill(juce::String const& name, juce::Point<int> screen)
{
    if (canvas.isGraph || getValue<bool>(canvas.presentationMode) || mcp::toybox::spellChipsJson(name.toStdString()).empty())
        return false;
    bool const locked = getValue<bool>(canvas.locked);
    if (locked && !playActive())
        return false; // Run without Play: no pill opens on a locked canvas (the band's rule)
    auto const pos = canvas.getLocalPoint(nullptr, screen.toFloat());
    Object* box = nullptr;
    for (int i = static_cast<int>(canvas.objects.size()) - 1; i >= 0; --i) {
        auto* o = canvas.objects[i];
        if (o && o->getBounds().reduced(Object::margin).toFloat().contains(pos)) {
            box = o;
            break;
        }
    }
    auto const selected = canvas.getSelectionOfType<Object>();
    bool boxSelected = false;
    juce::Rectangle<float> frame;
    for (auto* o : selected) {
        if (!o) continue;
        boxSelected = boxSelected || o == box;
        auto const b = o->getBounds().reduced(Object::margin).toFloat();
        frame = frame.isEmpty() ? b : frame.getUnion(b);
    }
    auto const where = mcp::toybox::dropOn(false, box != nullptr, boxSelected, !frame.isEmpty() && frame.expanded(6.0f).contains(pos));
    if (where == mcp::toybox::DropOn::Nothing)
        return false;
    bool const wasOpen = mcpSelectionPill && mcpSelectionPill->isVisible();
    if (where == mcp::toybox::DropOn::Box) {
        canvas.deselectAll();
        canvas.setSelected(box, true, false);
        if (canvas.editor) canvas.editor->updateCommandStatus();
    }
    bool const setPlay = locked && !mcpPlaySelect;
    if (locked) mcpPlaySelect = true; // the pill may show on this locked canvas, and the selection goes when it closes (as a band's)
    mcpPillRequested = true;
    mcpSelectionPillHideUntil = 0;
    mcpPillSketchMode = false;
    mcpPillDrawerMode = 0;
    mcpPillSpell = name;
    updateSelectionPill();
    if (mcpSelectionPill && mcpSelectionPill->isVisible()) {
        if (!wasOpen)
            mcpSelectionPill->setText(juce::String(), false); // a fresh pill: no words left from an earlier one ride with the card
        mcpSelectionPill->grabKeyboardFocus();
        repaintCanvasView();
        return true;
    }
    // no pill could open (a box is being typed in): nothing waits unseen, no selection lingers in Run, the box the card picked is let go
    mcpPillSpell = {};
    if (where == mcp::toybox::DropOn::Box && !setPlay)
        canvas.deselectAll();
    if (setPlay) {
        mcpPlaySelect = false;
        canvas.deselectAll();
    }
    repaintCanvasView();
    return false;
}

void CanvasMcpLayer::clearPillSpell()
{
    if (mcpPillSpell.isEmpty()) return;
    mcpPillSpell = {};
    updateSelectionPill(); // the words take the chip's room back
    if (mcpSelectionPill && mcpSelectionPill->isVisible())
        mcpSelectionPill->grabKeyboardFocus();
    repaintCanvasView();
}

// ── The layer's part: the switch, the band, the paint ─────────────────────────────────────────────────────────────────────────────
bool CanvasMcpLayer::playActive() const
{
    return playHoldsOn(&canvas);
}

bool CanvasMcpLayer::playSwitchOn()
{
    return playOn;
}

juce::Rectangle<float> CanvasMcpLayer::playBadgeRect() const
{
    if (!canvas.viewport || canvas.isGraph || !getValue<bool>(canvas.locked) || getValue<bool>(canvas.presentationMode) || !bridgeServes(&canvas))
        return {};
    auto const view = canvas.viewport->getViewArea();
    auto const r = mcp::play::badgeRect({ view.getX(), view.getY(), view.getWidth(), view.getHeight() }, getValue<float>(canvas.zoomScale));
    return { r.x, r.y, r.w, r.h };
}

void CanvasMcpLayer::repaintPlayArea(juce::Rectangle<float> area) const
{
    auto const a = area.getSmallestIntegerContainer().expanded(4);
    if (a.isEmpty()) return;
    canvas.repaint(a);
    if (auto* ed = canvas.editor; ed && canvas.isShowing()) {
        auto& surface = ed->nvgSurface;
        auto dirty = surface.getLocalArea(&canvas, a);
        if (canvas.viewport)
            dirty = dirty.getIntersection(surface.getLocalArea(canvas.viewport.get(), canvas.viewport->getLocalBounds()));
        if (!dirty.isEmpty())
            surface.invalidateArea(dirty);
    }
}

bool CanvasMcpLayer::playMouseDown(MouseEvent const& e)
{
    if (e.originalComponent != &canvas || e.mods.isRightButtonDown())
        return false;
    auto const pos = e.getEventRelativeTo(&canvas).position;
    // the badge: Play on / off
    if (auto const badge = playBadgeRect(); !badge.isEmpty() && badge.contains(pos)) {
        playOn = !playOn;
        if (!playOn && mcpPlaySelect)
            canvas.deselectAll();
        mcpPlayBand = {};
        repaintCanvasView();
        return true;
    }
    // the Shift band
    if (playActive() && e.mods.isShiftDown() && !e.mods.isAltDown() && !e.mods.isCommandDown()) {
        mcpPlayBand = { true, pos, pos };
        return true;
    }
    return false;
}

bool CanvasMcpLayer::playMouseDrag(MouseEvent const& e)
{
    if (!mcpPlayBand.active)
        return false;
    auto const before = juce::Rectangle<float>(mcpPlayBand.from, mcpPlayBand.to);
    mcpPlayBand.to = e.getEventRelativeTo(&canvas).position;
    repaintPlayArea(before.getUnion(juce::Rectangle<float>(mcpPlayBand.from, mcpPlayBand.to)));
    return true;
}

bool CanvasMcpLayer::playMouseUp(MouseEvent const& e)
{
    if (!mcpPlayBand.active)
        return false;
    mcpPlayBand.to = e.getEventRelativeTo(&canvas).position;
    auto const band = mcp::play::band(mcpPlayBand.from.x, mcpPlayBand.from.y, mcpPlayBand.to.x, mcpPlayBand.to.y);
    repaintPlayArea(juce::Rectangle<float>(mcpPlayBand.from, mcpPlayBand.to));
    mcpPlayBand = {};
    if (!playActive())
        return true; // the mode changed under the band: it selects nothing

    std::vector<mcp::play::Rect> rects;
    std::vector<Object*> boxes;
    for (auto* o : canvas.objects) {
        if (!o) continue;
        auto const b = o->getBounds().reduced(Object::margin).toFloat();
        rects.push_back({ b.getX(), b.getY(), b.getWidth(), b.getHeight() });
        boxes.push_back(o);
    }
    auto const hit = mcp::play::selectInBand(band, rects);
    canvas.deselectAll();
    if (hit.empty())
        return true;
    for (auto const i : hit)
        canvas.setSelected(boxes[i], true, false);
    if (canvas.editor) canvas.editor->updateCommandStatus();
    // The pill opens there, cursor in it; the canvas stays in Run (updateSelectionPill allows a locked canvas for mcpPlaySelect).
    mcpPlaySelect = true;
    mcpPillRequested = true;
    mcpSelectionPillHideUntil = 0;
    mcpPillSketchMode = false;
    mcpPillDrawerMode = 0;
    updateSelectionPill();
    if (mcpSelectionPill && mcpSelectionPill->isVisible()) {
        mcpSelectionPill->setText(juce::String(), false);
        mcpSelectionPill->grabKeyboardFocus();
    } else if (mcpPlaySelect) {
        // no pill could open (a box is being typed in): no selection may linger in Run (review M2)
        mcpPlaySelect = false;
        canvas.deselectAll();
    }
    repaintCanvasView();
    return true;
}

juce::Rectangle<float> CanvasMcpLayer::playSelectionFrame() const
{
    if (!mcpPlaySelect) return {};
    juce::Rectangle<float> u;
    for (auto* o : canvas.getSelectionOfType<Object>()) {
        if (!o) continue;
        auto const b = o->getBounds().reduced(Object::margin).toFloat();
        u = u.isEmpty() ? b : u.getUnion(b);
    }
    return u.isEmpty() ? u : u.expanded(6.0f);
}

void CanvasMcpLayer::paintPlay(NVGcontext* nvg)
{
    if (canvas.isGraph)
        return;
    NVGScopedState scoped(nvg);
    auto const blue = mcp::aiBlue;

    // 1. The band while she draws it, and the frame of what it selected (dashed blue, a light wash: v55 panel 1).
    auto drawFrame = [&](juce::Rectangle<float> r) {
        if (r.isEmpty()) return;
        nanovg::nvgBeginPath(nvg);
        nanovg::nvgRect(nvg, r.getX(), r.getY(), r.getWidth(), r.getHeight());
        nanovg::nvgFillColor(nvg, mcpai::colour(blue, 0.07f));
        nanovg::nvgFill(nvg);
        dashedRect(nvg, r, 5.0f, 3.0f);
        mcpai::strokeOutline(nvg, blue, 1.5f);
    };
    if (mcpPlayBand.active)
        drawFrame(juce::Rectangle<float>(mcpPlayBand.from, mcpPlayBand.to));
    else
        drawFrame(playSelectionFrame());

    // 2. The thing under the pointer: a yellow ring on the ai.* widget it would land on, the ghost card at the pointer.
    if (press.armed && press.ghostCanvas.getComponent() == &canvas) {
        if (auto* h = press.hover.getComponent()) {
            auto const r = hoverRectOn(canvas, h);
            nanovg::nvgBeginPath(nvg);
            nanovg::nvgRoundedRect(nvg, r.getX(), r.getY(), r.getWidth(), r.getHeight(), mcp::aiRadius);
            mcpai::strokeOutline(nvg, mcp::aiYellow, 3.0f);
        }
        auto const g = ghostRectAt(press.ghostAt, press.label);
        nanovg::nvgBeginPath(nvg);
        nanovg::nvgRoundedRect(nvg, g.getX() + 2.0f, g.getY() + 2.0f, g.getWidth(), g.getHeight(), 5.0f);
        nanovg::nvgFillColor(nvg, mcpai::colour(mcp::aiInk, 0.85f)); // the hard Bauhaus shadow
        nanovg::nvgFill(nvg);
        nanovg::nvgBeginPath(nvg);
        nanovg::nvgRoundedRect(nvg, g.getX(), g.getY(), g.getWidth(), g.getHeight(), 5.0f);
        nanovg::nvgFillColor(nvg, mcpai::colour(press.hover ? mcp::aiYellow : mcp::aiCream));
        nanovg::nvgFill(nvg);
        if (press.hover) {
            mcpai::strokeOutline(nvg, mcp::aiInk, 1.5f);
        } else {
            dashedRect(nvg, g, 4.0f, 3.0f); // nowhere to land yet: dashed
            mcpai::strokeOutline(nvg, mcp::aiInk, 1.5f);
        }
        mcpnvg::nvgFontFace(nvg, "Inter-Medium");
        mcpnvg::nvgFontSize(nvg, 13.0f);
        mcpnvg::nvgTextAlign(nvg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        nanovg::nvgFillColor(nvg, mcpai::colour(mcp::aiInk));
        mcpnvg::nvgText(nvg, g.getX() + 10.0f, g.getCentreY(), press.label, nullptr);
    }

    // 3. The Play badge (bottom-left, fixed screen size): yellow with a dashed ink rim while Play is on, paper "Run" while it is off.
    if (auto const b = playBadgeRect(); !b.isEmpty()) {
        float const zoom = std::max(0.05f, getValue<float>(canvas.zoomScale));
        float const r = b.getHeight() * 0.5f;
        nanovg::nvgBeginPath(nvg);
        nanovg::nvgRoundedRect(nvg, b.getX(), b.getY(), b.getWidth(), b.getHeight(), r);
        nanovg::nvgFillColor(nvg, mcpai::colour(playOn ? mcp::aiYellow : mcp::aiCream));
        nanovg::nvgFill(nvg);
        if (playOn) {
            dashedRect(nvg, b.reduced(1.0f / zoom), 4.0f / zoom, 2.5f / zoom);
            mcpai::strokeOutline(nvg, mcp::aiInk, 1.2f / zoom);
        } else {
            nanovg::nvgBeginPath(nvg);
            nanovg::nvgRoundedRect(nvg, b.getX(), b.getY(), b.getWidth(), b.getHeight(), r);
            mcpai::strokeOutline(nvg, mcp::aiGrey, 1.0f / zoom);
        }
        mcpnvg::nvgFontFace(nvg, "Inter-Medium");
        mcpnvg::nvgFontSize(nvg, 12.0f / zoom);
        mcpnvg::nvgTextAlign(nvg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nanovg::nvgFillColor(nvg, mcpai::colour(playOn ? mcp::aiInk : mcp::aiGrey));
        mcpnvg::nvgText(nvg, b.getCentreX(), b.getCentreY(), playOn ? "Play" : "Run", nullptr);
    }
}

// The canvas goes away under a press (a tab closed mid-drag): forget everything that pointed into it.
void CanvasMcpLayer::playCanvasGone()
{
    if (press.ghostCanvas.getComponent() == &canvas)
        press.ghostCanvas = nullptr;
    if (auto* o = press.moving.getComponent(); o && o->cnv == &canvas) {
        press.handle.cancel();
        press.moving = nullptr;
        press.pressEvent.reset();
    }
}
