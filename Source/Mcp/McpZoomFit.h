/*
 // Copyright (c) 2026 PlugData MCP Team
 // For information on usage and redistribution, and for a DISCLAIMER OF ALL
 // WARRANTIES, see the file, "LICENSE.txt," in this distribution.
*/

// Fork night (2026-12-03): the region "zoom to fit" frames, the part that needs neither Pd nor JUCE (unit-tested by
// Tests/mcp/zoom_fit_test.cpp through scripts/test-bridge-safety.sh).
//
// Owner live: zoom to fit "does nothing" on a canvas of three objects, and the MCP viewport fit replied "framed" with the
// view unchanged. Upstream's Canvas::zoomToFitAll always put a 20 px square at the canvas ORIGIN into the region, even when
// every object sat far from it, so the fit framed the empty stretch between the origin marker and the content. The region
// is now the union of the boxes of real Pd objects only: shown, finite, non-empty. The Play badge, Alphi, the pill, the
// talk line, ghosts, annotations, regions and the toy-box ghost are painted by the MCP layer (or are components beside the
// objects) and are never boxes of `Canvas::objects`: they are not handed in, and this file has no way to count them.
// Presentation mode and a canvas with no usable box keep upstream's rule (the origin square), so the fit never has an
// empty region.
//
// Night 2026-12-03 (owner): when something is selected, the fit frames the SELECTION (the union of the selected boxes that
// count), else all objects. A selected box that does not count (hidden, degenerate) is no selection: the fit then frames all.

#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

namespace mcp::zoomfit {

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
};

// One Pd object on the canvas, as the GUI holds it: its box in canvas coordinates and whether it is shown.
struct Box {
    Rect rect;
    bool shown = true;
    bool selected = false; // the artist's selection (Object::isSelected); frames only the selection when any counting box has it
};

constexpr float kOriginSide = 20.0f; // upstream's origin square (the fallback region)

inline bool finiteRect(Rect const& r)
{
    return std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.w) && std::isfinite(r.h);
}

// A box that may pull the fit: shown, finite, with an area.
inline bool counts(Box const& b)
{
    return b.shown && finiteRect(b.rect) && b.rect.w > 0.0f && b.rect.h > 0.0f;
}

inline Rect originSquare(float originX, float originY)
{
    return { originX, originY, kOriginSide, kOriginSide };
}

// The region to frame, before the margin: the union of the selected boxes that count when there are any, else of all the
// boxes that count; the origin square for presentation mode and for a canvas with no box that counts.
inline Rect region(std::vector<Box> const& objects, float originX, float originY, bool presentation)
{
    if (presentation)
        return originSquare(originX, originY);

    bool anySelected = false;
    for (auto const& o : objects)
        anySelected = anySelected || (o.selected && counts(o));

    bool any = false;
    float left = 0, top = 0, right = 0, bottom = 0;
    for (auto const& o : objects) {
        if (!counts(o) || (anySelected && !o.selected))
            continue;
        float const r = o.rect.x + o.rect.w;
        float const b = o.rect.y + o.rect.h;
        if (!any) {
            left = o.rect.x;
            top = o.rect.y;
            right = r;
            bottom = b;
            any = true;
        } else {
            left = std::min(left, o.rect.x);
            top = std::min(top, o.rect.y);
            right = std::max(right, r);
            bottom = std::max(bottom, b);
        }
    }
    if (!any)
        return originSquare(originX, originY);
    return { left, top, right - left, bottom - top };
}

} // namespace mcp::zoomfit
