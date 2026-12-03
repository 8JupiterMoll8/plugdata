/*
 // Copyright (c) 2026 PlugData MCP Team
 // For information on usage and redistribution, and for a DISCLAIMER OF ALL
 // WARRANTIES, see the file, "LICENSE.txt," in this distribution.
*/
#pragma once

// The v37 "little tags on the box" (night 2026-12-03, owner picture docs/research/kitchen-research-page/img/v37-tweak-tags.jpg) as NanoVG calls:
// the card of a tag that carries a bold line / a measurement word / a life, the red frame and dotted line of a stop mark, her red frame, and
// her short red note. The decisions (which look, which size, what the strip reads) are McpTagFace.h's; this file only draws them. Text and the
// close cross only: no chip row. Header-only, message thread, records into the async NanoVG context like every other overlay paint; it starts
// no timer and asks for no repaint.

#include <juce_gui_basics/juce_gui_basics.h>
#include "Mcp/CanvasMcpAiDraw.h"
#include "Mcp/McpTagFace.h"

namespace mcpai {

constexpr mcp::AiRgba kTagCardWhite { 0xFF, 0xFF, 0xFF, 255 };
constexpr mcp::AiRgba kTagCardPale { 0xF4, 0xEE, 0xDC, 255 };  // a change that is not measured (dashed)
constexpr mcp::AiRgba kTagCardOld { 0xEC, 0xE8, 0xDC, 255 };   // an old tag
constexpr mcp::AiRgba kTagCardStripOld { 0x6E, 0x6A, 0x60, 255 };
constexpr mcp::AiRgba kTagCardMuted { 0x71, 0x6B, 0x5E, 255 }; // the second line

/** A dashed line from (ax, ay) to (bx, by): dashes of `dash` px every `period` px (segments, the same on every renderer). */
inline void dashLine(NVGcontext* nvg, float ax, float ay, float bx, float by, float dash, float period)
{
    float const len = std::hypot(bx - ax, by - ay);
    if (!(len > 0.0f)) return;
    for (float t = 0.0f; t < len; t += period) {
        float const e = std::min(len, t + dash);
        nanovg::nvgMoveTo(nvg, ax + (bx - ax) * t / len, ay + (by - ay) * t / len);
        nanovg::nvgLineTo(nvg, ax + (bx - ax) * e / len, ay + (by - ay) * e / len);
    }
}

inline void dashedRect(NVGcontext* nvg, juce::Rectangle<float> r, mcp::AiRgba c, float width)
{
    nanovg::nvgBeginPath(nvg);
    dashLine(nvg, r.getX(), r.getY(), r.getRight(), r.getY(), 4.0f, 7.0f);
    dashLine(nvg, r.getRight(), r.getY(), r.getRight(), r.getBottom(), 4.0f, 7.0f);
    dashLine(nvg, r.getRight(), r.getBottom(), r.getX(), r.getBottom(), 4.0f, 7.0f);
    dashLine(nvg, r.getX(), r.getBottom(), r.getX(), r.getY(), 4.0f, 7.0f);
    strokeOutline(nvg, c, width);
}

struct TagCard {
    juce::Rectangle<float> frame;       // the tag's frame (canvas px), mcp::tagface::tagSizeOf wide and high
    mcp::AiTag glyph = mcp::AiTag::Guess;
    mcp::tagface::TagLook look;
    juce::String title, text;           // the bold line, the second line
    bool grey = false;                  // aged or calmed
    bool hovered = false, closeHovered = false;
    float lifeLeft = 1.0f;              // the running-out bar
    float closeSlot = 16.0f;
};

inline mcp::AiRgba glyphColour(mcp::AiTag g)
{
    switch (g) {
    case mcp::AiTag::Warn: return mcp::aiRed;
    case mcp::AiTag::Info: return mcp::aiBlue;
    default: return mcp::aiYellow; // changed (the yellow square) and anything else on a card
    }
}

inline void drawTagCard(NVGcontext* nvg, TagCard const& c)
{
    using namespace mcp::tagface;
    NVGScopedState scoped(nvg);
    auto const& f = c.frame;
    auto const& look = c.look;
    float const old = c.grey ? 1.0f : 0.0f;

    // the hard shadow of a solid card (a dashed one lies flat on the canvas)
    if (!look.dashed) {
        nanovg::nvgBeginPath(nvg);
        nanovg::nvgRoundedRect(nvg, f.getX() + 2.0f, f.getY() + 2.0f, f.getWidth(), f.getHeight(), mcp::aiRadius);
        nanovg::nvgFillColor(nvg, colour(mcp::aiInk, old > 0.0f ? 0.3f : 1.0f));
        nanovg::nvgFill(nvg);
    }
    // the body
    nanovg::nvgBeginPath(nvg);
    nanovg::nvgRoundedRect(nvg, f.getX(), f.getY(), f.getWidth(), f.getHeight(), mcp::aiRadius);
    nanovg::nvgFillColor(nvg, colour(look.dashed ? kTagCardPale : (c.grey ? kTagCardOld : kTagCardWhite)));
    nanovg::nvgFill(nvg);
    if (look.dashed) {
        dashedRect(nvg, f.reduced(0.5f), mcp::aiGrey, 1.2f);
    } else {
        nanovg::nvgBeginPath(nvg);
        nanovg::nvgRoundedRect(nvg, f.getX() + 0.5f, f.getY() + 0.5f, f.getWidth() - 1.0f, f.getHeight() - 1.0f, mcp::aiRadius);
        strokeOutline(nvg, c.grey ? mcp::aiGrey : mcp::aiInk, c.grey ? 1.2f : 1.5f);
    }
    float const bottomRoom = (look.strip ? kCardStripH : 0.0f) + (look.bar ? kCardBarH : 0.0f);
    // the kind's colour down the left edge (a dashed or an old card has none)
    if (!look.dashed && !c.grey) {
        nanovg::nvgBeginPath(nvg);
        nanovg::nvgRect(nvg, f.getX() + 1.0f, f.getY() + 1.0f, kCardBarW, f.getHeight() - 2.0f - bottomRoom);
        nanovg::nvgFillColor(nvg, colour(glyphColour(c.glyph)));
        nanovg::nvgFill(nvg);
    }
    // the glyph, the bold line, the second line
    float const line1Y = f.getY() + kCardPadY + kCardLineH * 0.5f;
    drawGlyph(nvg, c.glyph, f.getX() + kCardBarW + 9.0f, line1Y, 0, look.hollowGlyph);
    float const textLeft = f.getX() + kCardBarW + mcp::aiTagGlyphSlotPx;
    {
        NVGScopedState scopedText(nvg);
        nanovg::nvgScissor(nvg, textLeft - 1.0f, f.getY(), std::max(20.0f, f.getWidth() - kCardBarW - mcp::aiTagGlyphSlotPx - c.closeSlot), f.getHeight());
        auto const ink = c.grey ? mcp::aiGrey : mcp::aiInk;
        mcpnvg::nvgFontFace(nvg, "Inter-Bold");
        mcpnvg::nvgFontSize(nvg, 12.5f);
        mcpnvg::nvgTextAlign(nvg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        nanovg::nvgFillColor(nvg, colour(ink));
        mcpnvg::nvgText(nvg, textLeft, line1Y, (c.title.isNotEmpty() ? c.title : c.text).toRawUTF8(), nullptr);
        if (c.title.isNotEmpty() && c.text.isNotEmpty()) {
            mcpnvg::nvgFontFace(nvg, "Inter");
            mcpnvg::nvgFontSize(nvg, 12.0f);
            nanovg::nvgFillColor(nvg, colour(c.grey ? mcp::aiGrey : kTagCardMuted));
            mcpnvg::nvgText(nvg, textLeft, line1Y + kCardLineH, c.text.toRawUTF8(), nullptr);
        }
    }
    // the black strip: MEASURED, or how long ago (grey)
    if (look.strip) {
        float const sy = f.getBottom() - kCardStripH - (look.bar ? kCardBarH : 0.0f) - 1.0f;
        nanovg::nvgBeginPath(nvg);
        nanovg::nvgRect(nvg, f.getX() + 1.0f, sy, f.getWidth() - 2.0f, kCardStripH);
        nanovg::nvgFillColor(nvg, colour(c.grey ? kTagCardStripOld : mcp::aiInk));
        nanovg::nvgFill(nvg);
        mcpnvg::nvgFontFace(nvg, "Inter-Bold");
        mcpnvg::nvgFontSize(nvg, 9.0f);
        mcpnvg::nvgTextAlign(nvg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        nanovg::nvgFillColor(nvg, colour(kTagCardWhite));
        mcpnvg::nvgText(nvg, textLeft, sy + kCardStripH * 0.5f + 0.5f, look.stripText.c_str(), nullptr);
    }
    // the bar that runs out
    if (look.bar) {
        float const bx = f.getX() + kCardBarW + 8.0f, bw = std::max(8.0f, f.getWidth() - kCardBarW - 18.0f);
        float const by = f.getBottom() - kCardBarH + 1.0f;
        nanovg::nvgBeginPath(nvg);
        nanovg::nvgRect(nvg, bx, by, bw, 4.0f);
        nanovg::nvgFillColor(nvg, colour(kTagCardWhite));
        nanovg::nvgFill(nvg);
        nanovg::nvgBeginPath(nvg);
        nanovg::nvgRect(nvg, bx, by, bw * std::clamp(c.lifeLeft, 0.0f, 1.0f), 4.0f);
        nanovg::nvgFillColor(nvg, colour(mcp::aiYellow));
        nanovg::nvgFill(nvg);
        nanovg::nvgBeginPath(nvg);
        nanovg::nvgRect(nvg, bx - 0.5f, by - 0.5f, bw + 1.0f, 5.0f);
        strokeOutline(nvg, mcp::aiInk, 1.0f);
    }
    // on hover: the close cross (grey until the pointer is on it), at the first line
    if (c.hovered) {
        float const cx = f.getRight() - c.closeSlot * 0.5f;
        nanovg::nvgBeginPath(nvg);
        nanovg::nvgMoveTo(nvg, cx - 3.0f, line1Y - 3.0f);
        nanovg::nvgLineTo(nvg, cx + 3.0f, line1Y + 3.0f);
        nanovg::nvgMoveTo(nvg, cx + 3.0f, line1Y - 3.0f);
        nanovg::nvgLineTo(nvg, cx - 3.0f, line1Y + 3.0f);
        nanovg::nvgStrokeColor(nvg, colour(mcp::aiInk, c.closeHovered ? 1.0f : 0.6f));
        nanovg::nvgStrokeWidth(nvg, c.closeHovered ? mcp::aiLineWidthActive : mcp::aiLineWidth);
        nanovg::nvgStroke(nvg);
    }
}

/** The red frame round the boxes a stop mark or her edit is about (canvas px), 3 px of air, 2 px wide. */
inline void drawRedFrame(NVGcontext* nvg, juce::Rectangle<float> group, float alpha)
{
    auto const g = group.expanded(3.0f);
    nanovg::nvgBeginPath(nvg);
    nanovg::nvgRoundedRect(nvg, g.getX(), g.getY(), g.getWidth(), g.getHeight(), mcp::aiRadius);
    nanovg::nvgStrokeColor(nvg, colour(mcp::aiRed, alpha));
    nanovg::nvgStrokeWidth(nvg, mcp::aiLineWidthActive);
    nanovg::nvgStroke(nvg);
}

/** The dotted line of a stop mark from the bottom of the stopped box down to the next box (`to`, canvas px; empty = 40 px down), with its words
 *  beside it ("silent from here") in grey. */
inline void drawStopLine(NVGcontext* nvg, juce::Rectangle<float> group, juce::Rectangle<float> to, juce::String const& label, NVGcolor halo, float alpha)
{
    float const x = group.getCentreX();
    float const y0 = group.getBottom() + 3.0f;
    float const y1 = to.isEmpty() ? y0 + 40.0f : std::max(y0 + 12.0f, to.getY() - 3.0f);
    nanovg::nvgBeginPath(nvg);
    for (float y = y0; y < y1; y += 5.0f) { // dots 2 px long every 5 px
        nanovg::nvgMoveTo(nvg, x, y);
        nanovg::nvgLineTo(nvg, x, std::min(y1, y + 2.0f));
    }
    nanovg::nvgStrokeColor(nvg, colour(mcp::aiInk, alpha));
    nanovg::nvgStrokeWidth(nvg, 1.5f);
    nanovg::nvgStroke(nvg);
    drawHaloText(nvg, x + 10.0f, (y0 + y1) * 0.5f, label.toRawUTF8(), halo, colour(mcp::aiGrey, alpha), "Inter", 11.5f);
}

} // namespace mcpai
