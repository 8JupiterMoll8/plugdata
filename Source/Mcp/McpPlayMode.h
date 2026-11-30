/*
 // Copyright (c) 2026 PlugData MCP Team
 // For information on usage and redistribution, and for a DISCLAIMER OF ALL
 // WARRANTIES, see the file, "LICENSE.txt," in this distribution.
*/

// Fork night C (2026-11-30): PLAY MODE, the parts that need neither Pd nor JUCE (unit-tested by Tests/mcp/play_mode_test.cpp through
// scripts/test-bridge-safety.sh). Picture: docs/research/ai-midi-face-v5/v55-play-mode.png in the MCP repo.
//
// Play = Run + two more things her hands can do, nothing else changes:
//   1. Shift-drag on the empty glass draws a band; the boxes it touches are selected (the canvas stays locked: every widget, knob and key
//      keeps its mouse) and the selection pill opens right there, with the cursor in it. Escape, a click on the glass, or a click away
//      with nothing typed ends it and the selection goes.
//   2. An ai.* widget (a pd-lua box whose class is ai-<name> or ai.<name>) moves by its TITLE STRIP: the top kHandlePx of the box.
//      A press there waits: moved more than kMoveStartPx = the box moves (one undo step "Move" at the release); let go without moving =
//      the press and release reach the widget as a normal click (late by the click's length, nothing lost).
// Everything else stays Run. Play is not a lock state of its own: it is Run (canvas locked, not presentation, not a graph) with the
// Play switch on. The switch is the small "Play" badge in the bottom-left corner of a canvas in Run (a click turns it off, it then reads
// "Run"; on by default; kept for this run of PlugData only: nothing is written into a patch or the settings).
//
// Why a badge and not a third button in the bottom bar: Play needs no lock state of its own (every upstream `locked` check is already
// right for it: widgets hear the mouse because the canvas IS locked), Ctrl+E and the Edit/Run button keep working exactly as before,
// and the bottom bar (Statusbar.cpp, an upstream file) gets no hunk.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

namespace mcp::play {

constexpr float kHandlePx = 12.0f;   // the title strip: the top of the widget box, widget-local (unzoomed) px
constexpr float kMoveStartPx = 4.0f; // a press in the strip becomes a move past this distance (canvas px)
constexpr float kBandMinPx = 3.0f;   // a band smaller than this on both sides selects nothing (a shift-click)

// The badge, in SCREEN px (drawn at a fixed size whatever the zoom), from the bottom-left corner of the visible canvas.
constexpr float kBadgeW = 46.0f;
constexpr float kBadgeH = 20.0f;
constexpr float kBadgeMargin = 10.0f;

struct Rect {
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
    float right() const { return x + w; }
    float bottom() const { return y + h; }
    bool empty() const { return !(w > 0.0f) || !(h > 0.0f); }
    bool contains(float px, float py) const { return px >= x && py >= y && px < right() && py < bottom(); }
    bool intersects(Rect const& o) const { return !empty() && !o.empty() && x < o.right() && o.x < right() && y < o.bottom() && o.y < bottom(); }
};

// Play holds: the switch is on, the canvas is locked (Run), not in presentation and not a graph drawn inside another box.
inline bool active(bool playOn, bool locked, bool presentation, bool isGraph)
{
    return playOn && locked && !presentation && !isGraph;
}

// Is a box of this class (or box text's first word) an ai.* widget? ai-<name> / ai.<name>, an optional pd-lua `:gfx` shadow suffix;
// <name> = a lower-case letter, then lower-case letters, digits, `_`, `.`, `-`, `~` (ai.loop~). Max 40 characters. Not ai. alone.
inline bool isAiWidgetClass(char const* name)
{
    if (!name) return false;
    std::string n(name);
    if (n.size() > 4 && n.compare(n.size() - 4, 4, ":gfx") == 0) n.resize(n.size() - 4);
    if (n.size() < 4 || n.size() > 40) return false;
    if (n[0] != 'a' || n[1] != 'i' || (n[2] != '-' && n[2] != '.')) return false;
    if (n[3] < 'a' || n[3] > 'z') return false;
    for (std::size_t i = 4; i < n.size(); ++i) {
        char const c = n[i];
        bool const ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-' || c == '~';
        if (!ok) return false;
    }
    return true;
}

// A press at widget-local y (unzoomed) in a box `boxH` high: in the title strip? The strip is at most half the box (a tiny widget keeps
// most of itself for her hand).
inline bool inHandle(float localY, float boxH)
{
    if (!std::isfinite(localY) || !std::isfinite(boxH) || boxH <= 0.0f) return false;
    return localY >= 0.0f && localY < std::min(kHandlePx, boxH * 0.5f);
}

// The band from the press to the pointer, any direction.
inline Rect band(float ax, float ay, float bx, float by)
{
    return { std::min(ax, bx), std::min(ay, by), std::fabs(bx - ax), std::fabs(by - ay) };
}

// The indices of the boxes a finished band touches (in their order); none for a band smaller than kBandMinPx on both sides.
inline std::vector<std::size_t> selectInBand(Rect const& b, std::vector<Rect> const& boxes)
{
    std::vector<std::size_t> out;
    if (b.w < kBandMinPx && b.h < kBandMinPx) return out;
    Rect const hit { b.x, b.y, std::max(b.w, 1.0f), std::max(b.h, 1.0f) };
    for (std::size_t i = 0; i < boxes.size(); ++i)
        if (hit.intersects(boxes[i])) out.push_back(i);
    return out;
}

// The badge in canvas coordinates: `view` is the visible part of the canvas (canvas coordinates), `zoom` the canvas scale. Empty for a
// view that is not there or a zoom that is not a number.
inline Rect badgeRect(Rect const& view, float zoom)
{
    if (view.empty() || !std::isfinite(zoom) || zoom <= 0.0f) return {};
    float const z = 1.0f / zoom;
    return { view.x + kBadgeMargin * z, view.bottom() - (kBadgeMargin + kBadgeH) * z, kBadgeW * z, kBadgeH * z };
}

// The title-strip press on one widget, from press to release. Canvas coordinates. Message thread only.
enum class HandleStep {
    Pass,   // not this gesture's event: the widget gets it as usual
    Hold,   // pressed in the strip, not moved far enough yet: the widget gets nothing (yet)
    Move,   // the box follows: offset() from where it was
    Click,  // released without moving: hand the press and the release to the widget now
    Commit, // released after moving: the box stays at offset() (one undo step; nothing at offset 0)
};

class HandleGesture {
public:
    // A press. `take` = Play is on, the box is an ai.* widget and the press is in its strip. False: Pass (nothing held).
    bool down(bool take, float x, float y)
    {
        state = take ? State::Held : State::Idle;
        x0 = x;
        y0 = y;
        dx = dy = 0.0f;
        return take;
    }

    HandleStep drag(float x, float y)
    {
        if (state == State::Idle) return HandleStep::Pass;
        float const ox = x - x0, oy = y - y0;
        if (state == State::Held) {
            if (std::hypot(ox, oy) <= kMoveStartPx) return HandleStep::Hold;
            state = State::Moving;
        }
        dx = std::round(ox);
        dy = std::round(oy);
        return HandleStep::Move;
    }

    HandleStep up(float x, float y)
    {
        auto const was = state;
        if (was == State::Moving) drag(x, y);
        state = State::Idle;
        if (was == State::Held) return HandleStep::Click;
        if (was == State::Moving) return HandleStep::Commit; // back at the start: offset 0, the caller moves nothing (and no click: she dragged)
        return HandleStep::Pass;
    }

    // Forget a gesture (the box went away, the mode changed under the press). The next up() passes.
    void cancel() { state = State::Idle; }

    bool holding() const { return state != State::Idle; }
    bool moving() const { return state == State::Moving; }
    float offsetX() const { return dx; }
    float offsetY() const { return dy; }

private:
    enum class State { Idle, Held, Moving };
    State state = State::Idle;
    float x0 = 0.0f, y0 = 0.0f, dx = 0.0f, dy = 0.0f;
};

} // namespace mcp::play
