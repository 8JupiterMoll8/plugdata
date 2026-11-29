/*
 // Copyright (c) 2026 PlugData MCP Team
 // For information on usage and redistribution, and for a DISCLAIMER OF ALL
 // WARRANTIES, see the file, "LICENSE.txt," in this distribution.
*/

// Fork night A (2026-11-29), the canvas side of McpTalkLine.h:
//  - the floating pill on Pd objects drawn as the widget's talk line (+, the subject chip, his last sentence / her words, quick/deep, Enter);
//  - the pill docked exactly over a widget's talk line (McpPillDock.h, the focus word's rect), one line;
//  - after his answer: his head beside the selection, the blue bubble with ticks only where the server's word proves them, the yellow
//    tab (keep / no / another / words), the old text struck through beside a changed box, his new boxes dashed "new, Alphi's".
// Message thread only. Drawing records into the async NanoVG context; no timer starts here and paint never sets bounds.

#include <juce_gui_basics/juce_gui_basics.h>
#include "Utility/Config.h"
#include "Utility/Fonts.h"
#include "Utility/NVGTextShim.h"

#include "Mcp/CanvasMcpLayer.h"
#include "Mcp/CanvasMcpAiDraw.h"
#include "Canvas.h"
#include "Object.h"
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "Objects/ObjectBase.h"
#include "Pd/MCPBridge.h"
#include "Mcp/McpHost.h"

namespace {

constexpr mcp::AiRgba kField { 0xF7, 0xF5, 0xED, 255 };   // alphi-style.md: V5.FIELD
constexpr mcp::AiRgba kWhite { 0xFF, 0xFF, 0xFF, 255 };
constexpr mcp::AiRgba kMuted { 0x71, 0x6B, 0x5E, 255 };   // text-grade muted
constexpr mcp::AiRgba kPaleBlue { 0xB3, 0xBE, 0xD5, 255 };
constexpr char const* kBold = "Inter-Bold";
constexpr char const* kSemi = "Inter-SemiBold";
constexpr float kBubbleTextPx = 11.5f;

std::int64_t talkNowMs()
{
    return juce::Time::currentTimeMillis();
}

float textWidthOf(char const* face, float size, juce::String const& s)
{
    mcpnvg::TextState ts;
    ts.size = size;
    ts.face = face;
    return mcpnvg::textWidth(mcpnvg::fontFor(ts), s);
}

void text(NVGcontext* nvg, char const* face, float size, float x, float y, juce::String const& s, NVGcolor c, int align = NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE)
{
    mcpnvg::nvgFontFace(nvg, face);
    mcpnvg::nvgFontSize(nvg, size);
    mcpnvg::nvgTextAlign(nvg, align);
    nanovg::nvgFillColor(nvg, c);
    mcpnvg::nvgText(nvg, x, y, s.toRawUTF8(), nullptr);
}

// The whole text if it fits `room`, else its longest start with "..." (binary search, cached widths).
juce::String fitTo(char const* face, float size, juce::String const& s, float room)
{
    if (textWidthOf(face, size, s) <= room)
        return s;
    int lo = 0, hi = s.length();
    while (lo < hi) {
        int const mid = (lo + hi + 1) / 2;
        if (textWidthOf(face, size, s.substring(0, mid) + "...") <= room)
            lo = mid;
        else
            hi = mid - 1;
    }
    return s.substring(0, lo).trimEnd() + "...";
}

void roundRect(NVGcontext* nvg, float x, float y, float w, float h, float r, mcp::AiRgba fill, mcp::AiRgba edge, float edgeW)
{
    nanovg::nvgBeginPath(nvg);
    nanovg::nvgRoundedRect(nvg, x, y, w, h, r);
    nanovg::nvgFillColor(nvg, mcpai::colour(fill));
    nanovg::nvgFill(nvg);
    if (edgeW > 0.0f)
        mcpai::strokeOutline(nvg, edge, edgeW);
}

// The proof tick: a yellow disc with an ink check (alphi-style.md 5, "claim = proof").
void drawTick(NVGcontext* nvg, float cx, float cy)
{
    nanovg::nvgBeginPath(nvg);
    nanovg::nvgCircle(nvg, cx, cy, 7.0f);
    nanovg::nvgFillColor(nvg, mcpai::colour(mcp::aiYellow));
    nanovg::nvgFill(nvg);
    nanovg::nvgBeginPath(nvg);
    nanovg::nvgMoveTo(nvg, cx - 3.5f, cy + 0.2f);
    nanovg::nvgLineTo(nvg, cx - 1.0f, cy + 2.8f);
    nanovg::nvgLineTo(nvg, cx + 3.6f, cy - 2.6f);
    nanovg::nvgLineCap(nvg, NVG_ROUND);
    nanovg::nvgLineJoin(nvg, NVG_ROUND);
    mcpai::strokeOutline(nvg, mcp::aiInk, 1.9f);
}

// His head (alphi-style.md 6, the widget's head): blue body r9 on a hard ink block, white eyes looking left at the selection, the
// FIELD mouth, the antenna with a lit yellow tip.
void drawHead(NVGcontext* nvg, mcp::TalkRect h)
{
    float const cx = h.x + h.w * 0.5f;
    // antenna
    nanovg::nvgBeginPath(nvg);
    nanovg::nvgMoveTo(nvg, cx, h.y);
    nanovg::nvgLineTo(nvg, cx - 2.0f, h.y - 6.0f);
    mcpai::strokeOutline(nvg, mcp::aiInk, 1.5f);
    nanovg::nvgBeginPath(nvg);
    nanovg::nvgMoveTo(nvg, cx - 6.0f, h.y - 6.0f);
    nanovg::nvgLineTo(nvg, cx + 2.0f, h.y - 6.0f);
    nanovg::nvgLineTo(nvg, cx - 2.0f, h.y - 12.0f);
    nanovg::nvgClosePath(nvg);
    nanovg::nvgFillColor(nvg, mcpai::colour(mcp::aiYellow));
    nanovg::nvgFill(nvg);
    mcpai::strokeOutline(nvg, mcp::aiInk, 1.0f);
    // the block under it, then the body
    roundRect(nvg, h.x, h.y + 3.0f, h.w, h.h, 9.0f, mcp::aiInk, mcp::aiInk, 0.0f);
    roundRect(nvg, h.x, h.y, h.w, h.h, 9.0f, mcp::aiBlue, mcp::aiInk, 0.0f);
    // shine
    roundRect(nvg, h.x + 10.0f, h.y + 3.0f, h.w - 20.0f, 2.0f, 1.0f, kPaleBlue, kPaleBlue, 0.0f);
    for (float side : { -12.0f, 12.0f }) {
        nanovg::nvgBeginPath(nvg);
        nanovg::nvgCircle(nvg, cx + side, h.y + 16.0f, 7.5f);
        nanovg::nvgFillColor(nvg, mcpai::colour(kWhite));
        nanovg::nvgFill(nvg);
        nanovg::nvgBeginPath(nvg);
        nanovg::nvgCircle(nvg, cx + side - 3.4f, h.y + 16.0f, 3.3f); // looks left, at the boxes he changed
        nanovg::nvgFillColor(nvg, mcpai::colour(mcp::aiInk));
        nanovg::nvgFill(nvg);
    }
    roundRect(nvg, cx - 9.0f, h.y + 27.0f, 18.0f, 4.0f, 2.0f, kField, kField, 0.0f);
}

void drawKeyGlyph(NVGcontext* nvg, mcp::AnswerKey k, float cx, float cy)
{
    nanovg::nvgLineCap(nvg, NVG_ROUND);
    nanovg::nvgLineJoin(nvg, NVG_ROUND);
    nanovg::nvgBeginPath(nvg);
    switch (k) {
    case mcp::AnswerKey::Keep: // check, BLUE 2
        nanovg::nvgMoveTo(nvg, cx - 5.5f, cy);
        nanovg::nvgLineTo(nvg, cx - 1.8f, cy + 4.3f);
        nanovg::nvgLineTo(nvg, cx + 5.8f, cy - 4.5f);
        mcpai::strokeOutline(nvg, mcp::aiBlue, 2.6f);
        break;
    case mcp::AnswerKey::No: // cross, INK 2
        nanovg::nvgMoveTo(nvg, cx - 4.5f, cy - 4.5f);
        nanovg::nvgLineTo(nvg, cx + 4.5f, cy + 4.5f);
        nanovg::nvgMoveTo(nvg, cx + 4.5f, cy - 4.5f);
        nanovg::nvgLineTo(nvg, cx - 4.5f, cy + 4.5f);
        mcpai::strokeOutline(nvg, mcp::aiInk, 2.4f);
        break;
    case mcp::AnswerKey::Another: { // a 270 degree arc and a filled arrowhead
        nanovg::nvgArc(nvg, cx, cy, 5.8f, -juce::MathConstants<float>::halfPi, juce::MathConstants<float>::pi, NVG_HOLE); // NVG_HOLE = clockwise
        mcpai::strokeOutline(nvg, mcp::aiInk, 1.9f);
        nanovg::nvgBeginPath(nvg);
        nanovg::nvgMoveTo(nvg, cx - 0.5f, cy - 9.0f);
        nanovg::nvgLineTo(nvg, cx + 4.5f, cy - 5.8f);
        nanovg::nvgLineTo(nvg, cx - 0.5f, cy - 2.6f);
        nanovg::nvgClosePath(nvg);
        nanovg::nvgFillColor(nvg, mcpai::colour(mcp::aiInk));
        nanovg::nvgFill(nvg);
        break;
    }
    case mcp::AnswerKey::Words: // pencil: a filled parallelogram body and its tip, leaning up right
        nanovg::nvgMoveTo(nvg, cx - 2.6f, cy + 5.6f);
        nanovg::nvgLineTo(nvg, cx + 4.0f, cy - 1.0f);
        nanovg::nvgLineTo(nvg, cx + 6.2f, cy + 1.2f);
        nanovg::nvgLineTo(nvg, cx - 0.4f, cy + 7.8f);
        nanovg::nvgClosePath(nvg);
        nanovg::nvgMoveTo(nvg, cx + 4.6f, cy - 1.6f);
        nanovg::nvgLineTo(nvg, cx + 6.2f, cy - 7.4f);
        nanovg::nvgLineTo(nvg, cx + 6.8f, cy + 0.6f);
        nanovg::nvgClosePath(nvg);
        nanovg::nvgFillColor(nvg, mcpai::colour(mcp::aiInk));
        nanovg::nvgFill(nvg);
        nanovg::nvgBeginPath(nvg);
        nanovg::nvgMoveTo(nvg, cx - 2.6f, cy + 5.6f);
        nanovg::nvgLineTo(nvg, cx - 5.6f, cy + 8.0f);
        nanovg::nvgLineTo(nvg, cx - 0.4f, cy + 7.8f);
        nanovg::nvgClosePath(nvg);
        nanovg::nvgFill(nvg);
        break;
    default:
        break;
    }
}

juce::Rectangle<int> toInt(mcp::TalkRect r)
{
    return juce::Rectangle<float>(r.x, r.y, r.w, r.h).getSmallestIntegerContainer();
}

} // namespace

// ── his last sentence and the after-answer state ─────────────────────────────────────────────────────────────────────────

void CanvasMcpLayer::onTalkChat(juce::String const& role, juce::String const& text, juce::String const& mark)
{
    if (role != "ai")
        return; // `waiting`, `detail`, `thought`, `user`: not his sentence (the sidebar keeps them all)
    auto const line = juce::String::fromUTF8(mcp::PillAnswer::oneLine(text.toStdString(), mcp::PillAnswer::maxCodePoints).c_str());
    if (line.isEmpty())
        return;
    mcpAlphiLastLine = line;
    if (mcpSelectionPill && mcpSelectionPill->isVisible())
        repaintCanvasView(); // the talk line shows it while the field is empty
    if (!mcpAfter.waiting || talkNowMs() - mcpAfter.sentMs > mcp::kAnswerWaitMs)
        return;
    mcpAfter.shown = true;
    mcpAfter.sentence = line;
    // The server's word (services/talk-mark.ts) of THIS line; a later line without one keeps the proof the earlier one brought.
    auto const work = mcp::parseTalkWork(mark.toStdString());
    if (work.kind != mcp::TalkWorkKind::None || work.hasDb)
        mcpAfter.work = work;
    refreshAfterAnswer();
    repaintCanvasView();
}

void CanvasMcpLayer::armAfterAnswer(SmallArray<Object*> const& selected)
{
    if (!mcpAfter.drawn.isEmpty())
        canvas.repaint(mcpAfter.drawn.expanded(8));
    mcpAfter = {};
    mcpAfter.waiting = true;
    mcpAfter.sentMs = talkNowMs();
    if (canvas.pd) {
        auto patchPtr = canvas.patch.getPointer();
        if (t_canvas* cnv = patchPtr ? patchPtr.get() : nullptr)
            canvas.pd->getMcp()->answerMarks.startAnswer(cnv); // what he did before this prompt is not this answer's
    }
    for (auto* o : selected)
        if (o && o->getPointer()) mcpAfter.anchors.push_back(o->getPointer());
}

void CanvasMcpLayer::closeAfterAnswer()
{
    auto const area = mcpAfter.drawn;
    mcpAfter = {};
    if (!area.isEmpty())
        canvas.repaint(area.expanded(8));
    repaintCanvasView();
}

Object* CanvasMcpLayer::liveObjectOf(t_gobj* box) const
{
    if (!box)
        return nullptr;
    for (auto* o : canvas.objects)
        if (o && o->getPointer() == box)
            return o;
    return nullptr;
}

// The engine's marks since the prompt, kept only for boxes that are still on this canvas and still read as the AI left them (a
// box the artist edited since, or a pointer that now names another box, is left out). Message thread, outside paint.
void CanvasMcpLayer::refreshAfterAnswer()
{
    mcpAfter.marks.clear();
    if (canvas.pd) {
        auto patchPtr = canvas.patch.getPointer();
        t_canvas* cnv = patchPtr ? patchPtr.get() : nullptr;
        if (cnv) {
            for (auto const& m : canvas.pd->getMcp()->answerMarks.since(cnv, mcpAfter.sentMs)) {
                auto* o = liveObjectOf(const_cast<t_gobj*>(static_cast<t_gobj const*>(m.box)));
                if (!o || !o->gui)
                    continue;
                auto const now = mcp::talkline_detail::oneLine(o->gui->getText().toString().toStdString());
                if (now != m.after)
                    continue;
                mcpAfter.marks.push_back(m);
            }
        }
    }
    mcpAfter.rows = mcp::answerRows(mcpAfter.marks, mcpAfter.work);
}

bool CanvasMcpLayer::isPointOverAfterAnswer(juce::Point<int> canvasPt) const
{
    if (!mcpAfter.shown)
        return false;
    auto const p = canvasPt.toFloat();
    return mcpAfter.geo.tab.contains(p.x, p.y) || mcpAfter.geo.head.contains(p.x, p.y) || mcpAfter.geo.bubble.contains(p.x, p.y);
}

bool CanvasMcpLayer::handleAfterAnswerClick(juce::Point<int> canvasPt)
{
    if (!mcpAfter.shown || (mcpSelectionPill && mcpSelectionPill->isVisible()))
        return false;
    auto const p = canvasPt.toFloat();
    auto const key = mcp::answerKeyAt(mcpAfter.geo.tab, p.x, p.y);
    if (key == mcp::AnswerKey::None)
        return isPointOverAfterAnswer(canvasPt); // the head and the bubble swallow the click (no box under them)

    // the selection of the prompt again: "this" stays what she asked about
    auto const anchors = mcpAfter.anchors;
    auto reselect = [this, &anchors] {
        canvas.deselectAll();
        for (auto* g : anchors)
            if (auto* o = liveObjectOf(g)) canvas.setSelected(o, true);
    };
    switch (key) {
    case mcp::AnswerKey::Keep:
        closeAfterAnswer(); // kept: his marks go, the boxes stay as they are
        return true;
    case mcp::AnswerKey::No:
    case mcp::AnswerKey::Another: {
        reselect();
        auto const sel = canvas.getSelectionOfType<Object>();
        closeAfterAnswer();
        armAfterAnswer(sel);
        auto* laneBridge = canvas.pd ? canvas.pd->getMcp()->getMCPBridge() : nullptr;
        sendPillPrompt(mcp::answerKeyPrompt(key), laneBridge != nullptr && laneBridge->isPillDeepLane());
        return true;
    }
    case mcp::AnswerKey::Words:
        closeAfterAnswer();
        reselect();
        mcpSelectionPillHideUntil = 0;
        mcpPillRequested = true;
        updateSelectionPill();
        if (mcpSelectionPill && mcpSelectionPill->isVisible())
            mcpSelectionPill->grabKeyboardFocus();
        return true;
    default:
        return false;
    }
}

// ── the talk line ────────────────────────────────────────────────────────────────────────────────────────────────────────

void CanvasMcpLayer::layoutTalkLine(int pillW, SmallArray<Object*> const& selected)
{
    if (mcpPillDocked) {
        mcpTalkChip = mcpPillSubject; // the widget's own subject ("9 notes:"), shown, never sent
    } else {
        std::string first;
        if (selected.size() == 1 && selected[0] && selected[0]->gui)
            first = selected[0]->gui->getText().toString().toStdString();
        mcpTalkChip = juce::String::fromUTF8(mcp::selectionChipLabel(static_cast<std::size_t>(selected.size()), first).c_str());
    }
    float const chipTextW = mcpTalkChip.isEmpty() ? 0.0f : textWidthOf(kBold, mcp::kTalkChipTextPx, mcpTalkChip);
    mcpTalkLayout = mcp::talkLineLayout(static_cast<float>(pillW), chipTextW, static_cast<float>(pillLaneChipW - 6));
}

void CanvasMcpLayer::paintTalkLine(NVGcontext* nvg, juce::Rectangle<int> panel, bool deepLane)
{
    auto const& L = mcpTalkLayout;
    float const x0 = static_cast<float>(panel.getX());
    float const y0 = static_cast<float>(panel.getY());
    float const w = static_cast<float>(panel.getWidth());
    float const h = static_cast<float>(panel.getHeight());
    float const midY = y0 + h * 0.5f;
    bool const typing = mcpSelectionPill && mcpSelectionPill->hasKeyboardFocus(true);
    float const r = h * 0.5f;

    NVGScopedState scoped(nvg);
    // the yellow ring = the line listens to her keys (v59 state 3); paper at rest, white while she types (v61)
    if (typing) {
        nanovg::nvgBeginPath(nvg);
        nanovg::nvgRoundedRect(nvg, x0 - 2.5f, y0 - 2.5f, w + 5.0f, h + 5.0f, r + 2.5f);
        mcpai::strokeOutline(nvg, mcp::aiYellow, 3.0f);
    }
    roundRect(nvg, x0 + 0.5f, y0 + 0.5f, w - 1.0f, h - 1.0f, r, typing ? kWhite : kField, mcp::aiInk, 1.5f);

    // + : opens the drawer (the tools)
    float const pcx = x0 + mcp::kTalkPlusCx;
    nanovg::nvgBeginPath(nvg);
    nanovg::nvgCircle(nvg, pcx, midY, mcp::kTalkPlusR);
    nanovg::nvgFillColor(nvg, mcpai::colour(mcpPillDrawerMode != 0 ? mcp::aiYellow : kWhite));
    nanovg::nvgFill(nvg);
    mcpai::strokeOutline(nvg, mcp::aiInk, 1.5f);
    nanovg::nvgBeginPath(nvg);
    nanovg::nvgMoveTo(nvg, pcx - 4.0f, midY);
    nanovg::nvgLineTo(nvg, pcx + 4.0f, midY);
    nanovg::nvgMoveTo(nvg, pcx, midY - 4.0f);
    nanovg::nvgLineTo(nvg, pcx, midY + 4.0f);
    mcpai::strokeOutline(nvg, mcp::aiInk, 1.8f);

    // the subject chip: yellow, ink edge, bold ("lop~ 900:", "9 notes:")
    if (L.chipW > 0.0f) {
        float const cy = midY - mcp::kTalkChipH * 0.5f;
        roundRect(nvg, x0 + L.chipX, cy, L.chipW, mcp::kTalkChipH, mcp::kTalkChipH * 0.5f, mcp::aiYellow, mcp::aiInk, 1.0f);
        text(nvg, kBold, mcp::kTalkChipTextPx, x0 + L.chipX + mcp::kTalkChipPadX, midY + 0.5f, mcpTalkChip, mcpai::colour(mcp::aiInk));
    }

    // his last sentence while the field is empty: a blue square, "Alphi:" in blue, his words in ink (never an empty box)
    bool const otherHint = mcpActiveLens.isNotEmpty()
        || (canvas.pd && canvas.pd->getMcp()->getMCPBridge() && canvas.pd->getMcp()->getMCPBridge()->isVoiceCapturing());
    if (mcpSelectionPill && mcpSelectionPill->getText().isEmpty() && !otherHint) {
        float const alpha = typing ? 0.45f : 1.0f; // her caret sits on it while she types: his words step back
        float x = x0 + L.textX + 2.0f;
        float const room = x0 + L.textRight - x;
        if (mcpAlphiLastLine.isNotEmpty()) {
            nanovg::nvgBeginPath(nvg);
            nanovg::nvgRect(nvg, x, midY - 3.5f, 7.0f, 7.0f);
            nanovg::nvgFillColor(nvg, mcpai::colour(mcp::aiBlue, alpha));
            nanovg::nvgFill(nvg);
            x += 11.0f;
            text(nvg, kBold, mcp::kTalkTextPx, x, midY + 0.5f, "Alphi:", mcpai::colour(mcp::aiBlue, alpha));
            x += textWidthOf(kBold, mcp::kTalkTextPx, "Alphi:") + 6.0f;
            auto const shown = fitTo(kSemi, mcp::kTalkTextPx, mcpAlphiLastLine, std::max(0.0f, x0 + L.textRight - x));
            text(nvg, kSemi, mcp::kTalkTextPx, x, midY + 0.5f, shown, mcpai::colour(mcp::aiInk, alpha));
        } else if (room > 40.0f) {
            text(nvg, kSemi, mcp::kTalkTextPx, x, midY + 0.5f, fitTo(kSemi, mcp::kTalkTextPx, "click, say what to do", room),
                mcpai::colour(kMuted, alpha));
        }
    }

    // quick / deep: one click flips the lane (inverted while deep)
    {
        float const lw = static_cast<float>(pillLaneChipW - 6);
        float const lh = 16.0f;
        float const lx = x0 + L.laneX;
        float const ly = midY - lh * 0.5f;
        nanovg::nvgBeginPath(nvg);
        nanovg::nvgRoundedRect(nvg, lx + 0.5f, ly + 0.5f, lw - 1.0f, lh - 1.0f, lh * 0.5f);
        if (deepLane) {
            nanovg::nvgFillColor(nvg, mcpai::colour(mcp::aiInk));
            nanovg::nvgFill(nvg);
        } else {
            mcpai::strokeOutline(nvg, mcp::aiInk);
        }
        text(nvg, kSemi, 10.0f, lx + lw * 0.5f, midY + 0.5f, deepLane ? "deep" : "quick", mcpai::colour(deepLane ? mcp::aiCream : mcp::aiInk),
            NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
    }

    // the Enter keycap: white, ink edge, a 2 px block under it
    {
        float const kw = mcp::kTalkEnterW;
        float const kh = std::min(20.0f, h - 8.0f);
        float const kx = x0 + L.enterX;
        float const ky = midY - kh * 0.5f - 1.0f;
        roundRect(nvg, kx, ky + 2.0f, kw, kh, 4.0f, mcp::aiInk, mcp::aiInk, 0.0f);
        roundRect(nvg, kx, ky, kw, kh, 4.0f, kWhite, mcp::aiInk, 1.0f);
        text(nvg, kBold, 10.5f, kx + 7.0f, ky + kh * 0.5f + 0.5f, "Enter", mcpai::colour(mcp::aiInk));
        float const ax = kx + kw - 9.0f;
        float const ay = ky + kh * 0.5f;
        nanovg::nvgBeginPath(nvg);
        nanovg::nvgMoveTo(nvg, ax, ay - 4.0f);
        nanovg::nvgLineTo(nvg, ax, ay + 1.0f);
        nanovg::nvgLineTo(nvg, ax - 6.0f, ay + 1.0f);
        mcpai::strokeOutline(nvg, mcp::aiInk, 1.3f);
        nanovg::nvgBeginPath(nvg);
        nanovg::nvgMoveTo(nvg, ax - 8.5f, ay + 1.0f);
        nanovg::nvgLineTo(nvg, ax - 5.5f, ay - 1.6f);
        nanovg::nvgLineTo(nvg, ax - 5.5f, ay + 3.6f);
        nanovg::nvgClosePath(nvg);
        nanovg::nvgFillColor(nvg, mcpai::colour(mcp::aiInk));
        nanovg::nvgFill(nvg);
    }
}

// ── after the answer ─────────────────────────────────────────────────────────────────────────────────────────────────────

void CanvasMcpLayer::paintAfterAnswer(NVGcontext* nvg)
{
    if (!mcpAfter.shown || (mcpSelectionPill && mcpSelectionPill->isVisible()))
        return;
    if (talkNowMs() - mcpAfter.sentMs > mcp::kAnswerWaitMs) // an old view that nobody answered: gone (no timer: the next paint)
        return;

    // the anchor: the selection she asked about, else the boxes he marked
    juce::Rectangle<int> anchor;
    auto addBox = [&anchor](Object const* o) {
        if (!o) return;
        auto const b = o->getBounds().reduced(Object::margin);
        anchor = anchor.isEmpty() ? b : anchor.getUnion(b);
    };
    for (auto* g : mcpAfter.anchors)
        addBox(liveObjectOf(g));
    for (auto const& m : mcpAfter.marks)
        addBox(liveObjectOf(const_cast<t_gobj*>(static_cast<t_gobj const*>(m.box))));
    if (anchor.isEmpty())
        return;

    NVGScopedState scoped(nvg);
    juce::Rectangle<int> drawn;

    // the marks on the boxes: the old text struck through ("2400 was"), his new boxes dashed "new, Alphi's"
    for (auto const& m : mcpAfter.marks) {
        auto* o = liveObjectOf(const_cast<t_gobj*>(static_cast<t_gobj const*>(m.box)));
        if (!o)
            continue;
        auto const b = o->getBounds().reduced(Object::margin).toFloat();
        float const midY = b.getCentreY();
        if (m.kind == mcp::AnswerMarkKind::New) {
            nanovg::nvgBeginPath(nvg);
            nanovg::nvgRoundedRect(nvg, b.getX() - 3.0f, b.getY() - 3.0f, b.getWidth() + 6.0f, b.getHeight() + 6.0f, 4.0f);
            nanovg::nvgDashLength(nvg, 4.0f);
            nanovg::nvgLineStyle(nvg, NVG_LINE_DASHED);
            mcpai::strokeOutline(nvg, mcp::aiBlue, 1.5f);
            nanovg::nvgLineStyle(nvg, NVG_LINE_SOLID);
            juce::String const label("new, Alphi's");
            text(nvg, kBold, 10.5f, b.getRight() + 10.0f, midY, label, mcpai::colour(mcp::aiBlue));
            drawn = drawn.getUnion(juce::Rectangle<float>(b.getX() - 4.0f, b.getY() - 4.0f, b.getWidth() + 20.0f + textWidthOf(kBold, 10.5f, label), b.getHeight() + 8.0f).getSmallestIntegerContainer());
        } else {
            auto const old = juce::String::fromUTF8(mcp::beforeTail(m.before, m.after).c_str());
            float const x = b.getRight() + 12.0f;
            float const ow = textWidthOf(kSemi, 11.0f, old);
            text(nvg, kSemi, 11.0f, x, midY, old, mcpai::colour(mcp::aiRed));
            nanovg::nvgBeginPath(nvg);
            nanovg::nvgMoveTo(nvg, x - 1.0f, midY + 0.5f);
            nanovg::nvgLineTo(nvg, x + ow + 1.0f, midY + 0.5f);
            mcpai::strokeOutline(nvg, mcp::aiRed, 1.5f);
            text(nvg, kSemi, 10.5f, x + ow + 6.0f, midY, "was", mcpai::colour(kMuted));
            drawn = drawn.getUnion(juce::Rectangle<float>(x - 2.0f, midY - 9.0f, ow + 36.0f, 18.0f).getSmallestIntegerContainer());
        }
    }

    // the bubble's lines: the engine's rows (ticked only by the server's word), else his sentence
    std::vector<mcp::BubbleRow> rows = mcpAfter.rows;
    if (rows.empty() && mcpAfter.sentence.isNotEmpty())
        rows.push_back({ mcpAfter.sentence.toStdString(), false });
    if (rows.empty())
        return;
    std::vector<juce::String> shown;
    float widest = 0.0f;
    for (auto const& r : rows) {
        auto const s = fitTo(kBold, kBubbleTextPx, juce::String::fromUTF8(r.text.c_str()), 300.0f);
        widest = std::max(widest, textWidthOf(kBold, kBubbleTextPx, s));
        shown.push_back(s);
    }
    bool const anyTick = std::any_of(rows.begin(), rows.end(), [](mcp::BubbleRow const& r) { return r.tick; });
    float const bubbleW = widest + 24.0f + (anyTick ? 26.0f : 0.0f);
    auto const geo = mcp::afterAnswerGeometry({ static_cast<float>(anchor.getX()), static_cast<float>(anchor.getY()),
                                                  static_cast<float>(anchor.getWidth()), static_cast<float>(anchor.getHeight()) },
        bubbleW, rows.size());
    mcpAfter.geo = geo;

    // bubble: BLUE, r10, the tail pointing down at his antenna
    auto const& bb = geo.bubble;
    roundRect(nvg, bb.x, bb.y, bb.w, bb.h, 10.0f, mcp::aiBlue, mcp::aiBlue, 0.0f);
    float const tailX = geo.head.x + geo.head.w * 0.5f;
    nanovg::nvgBeginPath(nvg);
    nanovg::nvgMoveTo(nvg, tailX - 6.0f, bb.y + bb.h - 0.5f);
    nanovg::nvgLineTo(nvg, tailX + 6.0f, bb.y + bb.h - 0.5f);
    nanovg::nvgLineTo(nvg, tailX, bb.y + bb.h + mcp::kBubbleTail);
    nanovg::nvgClosePath(nvg);
    nanovg::nvgFillColor(nvg, mcpai::colour(mcp::aiBlue));
    nanovg::nvgFill(nvg);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        float const ry = bb.y + mcp::kBubblePadY + (static_cast<float>(i) + 0.5f) * mcp::kBubbleRowH;
        text(nvg, kBold, kBubbleTextPx, bb.x + 12.0f, ry + 0.5f, shown[i], mcpai::colour(kField));
        if (rows[i].tick)
            drawTick(nvg, bb.x + bb.w - 16.0f, ry);
    }

    drawHead(nvg, geo.head);

    // the yellow tab: keep / no / another / words
    auto const& tb = geo.tab;
    roundRect(nvg, tb.x, tb.y, tb.w, tb.h, 3.0f, mcp::aiYellow, mcp::aiInk, 2.0f);
    for (int i = 0; i < mcp::kTabKeys; ++i) {
        auto const kr = mcp::answerKeyRect(tb, i);
        roundRect(nvg, kr.x, kr.y + 2.0f, kr.w, kr.h - 2.0f, 2.0f, mcp::aiInk, mcp::aiInk, 0.0f);
        roundRect(nvg, kr.x, kr.y, kr.w, kr.h - 2.0f, 2.0f, kField, mcp::aiInk, 1.5f);
        drawKeyGlyph(nvg, static_cast<mcp::AnswerKey>(i + 1), kr.x + kr.w * 0.5f, kr.y + (kr.h - 2.0f) * 0.5f);
    }

    drawn = drawn.getUnion(toInt(bb).expanded(2, 12)).getUnion(toInt(geo.head).expanded(4, 16)).getUnion(toInt(tb).expanded(4));
    mcpAfter.drawn = drawn;
}

// ── the dock ─────────────────────────────────────────────────────────────────────────────────────────────────────────────

bool CanvasMcpLayer::dockedPillTarget(SmallArray<Object*> const& selected, Object*& box, mcp::PillDock& dock) const
{
    if (!mcpWidgetFocus.active || !mcpWidgetFocus.target.dock.docked || selected.size() != 1 || !selected[0])
        return false;
    if (selected[0]->getPointer() != mcpWidgetFocus.box)
        return false; // she selected something else: the floating talk line again
    box = selected[0];
    dock = mcpWidgetFocus.target.dock;
    return true;
}

juce::Rectangle<int> CanvasMcpLayer::dockedPillFrame(Object const& box, mcp::PillDock const& dock) const
{
    // the widget's content origin (its pixels start inside the object margin), canvas coordinates; the canvas transform zooms it
    auto const origin = box.getBounds().reduced(Object::margin).getPosition();
    return { origin.x + dock.x, origin.y + dock.y, dock.w, dock.h };
}

void CanvasMcpLayer::followDockedPill()
{
    if (!mcpPillDocked || !mcpSelectionPill || !mcpSelectionPill->isVisible())
        return;
    auto const selected = canvas.getSelectionOfType<Object>();
    Object* box = nullptr;
    mcp::PillDock dock;
    if (!dockedPillTarget(selected, box, dock) || !box)
        return;
    auto const f = dockedPillFrame(*box, dock);
    if (f == mcpSelectionPillFrame)
        return; // nothing moved: no bounds are set (the 2026-11-26 experiment set them twice per tick)
    auto const old = mcpSelectionPillFrame;
    mcpSelectionPillFrame = f;
    int const edH = std::min(30, std::max(16, f.getHeight() - 2));
    mcpSelectionPill->setBounds(f.getX() + static_cast<int>(mcpTalkLayout.textX), f.getY() + (f.getHeight() - edH) / 2,
        std::max(40, static_cast<int>(mcpTalkLayout.textRight - mcpTalkLayout.textX)), edH);
    canvas.repaint(old.getUnion(f).expanded(6));
    repaintCanvasView();
}
