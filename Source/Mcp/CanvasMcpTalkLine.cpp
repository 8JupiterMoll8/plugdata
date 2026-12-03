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

#include <cmath>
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

// His last sentence is one for the whole app (the bridge's chat reaches every canvas layer, and a tab opened later must show it too).
// Message thread only.
juce::String& sharedLastLine()
{
    static juce::String line;
    return line;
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
    // The artist's prompt as the server echoes it (`/chat/msg user`, from the pill, the sidebar or Claude Code's thread): on the canvas
    // she is looking at, with boxes selected, his answer will be shown beside them. A pill prompt armed already (a moment ago): kept.
    if (role == "user") {
        auto const now = mcp::answerNowMs();
        bool const armedJustNow = mcpAfter.waiting && !mcpAfter.shown && now - mcpAfter.sentMs < 5000;
        if (!armedJustNow && canvas.isShowing()) {
            auto const selected = canvas.getSelectionOfType<Object>();
            if (!selected.empty())
                armAfterAnswer(selected);
        }
        return;
    }
    if (role != "ai")
        return; // `waiting`, `detail`, `thought`, `user`: not his sentence (the sidebar keeps them all)
    auto const line = juce::String::fromUTF8(mcp::PillAnswer::oneLine(text.toStdString(), mcp::PillAnswer::maxCodePoints).c_str());
    if (line.isEmpty())
        return;
    mcpAlphiLastLine = line;
    sharedLastLine() = line;
    if (mcpSelectionPill && mcpSelectionPill->isVisible())
        repaintCanvasView(); // the talk line shows it while the field is empty
    auto const now = mcp::answerNowMs();
    if (!mcpAfter.waiting || now - mcpAfter.sentMs > mcp::kAnswerWaitMs)
        return;
    mcpAfter.shown = true;
    mcpAfter.sentence = line;
    // The server's word (services/talk-mark.ts) of THIS line. A later line without one keeps the earlier proof, but that proof
    // covers only the marks made before it arrived (provenMs): a later change of his is said without a tick.
    auto const work = mcp::parseTalkWork(mark.toStdString());
    if (work.kind != mcp::TalkWorkKind::None || work.hasDb) {
        mcpAfter.work = work;
        mcpAfter.provenMs = now;
        mcpAfter.provenLine = line; // an explanation's bubble says this line's first words (the word was sent with it)
    }
    refreshAfterAnswer();
    repaintCanvasView();
}

void CanvasMcpLayer::armAfterAnswer(SmallArray<Object*> const& selected)
{
    if (!mcpAfter.drawn.isEmpty())
        canvas.repaint(mcpAfter.drawn.expanded(8));
    mcpAfter = {};
    mcpAfter.waiting = true;
    mcpAfter.sentMs = mcp::answerNowMs();
    if (canvas.pd) {
        auto patchPtr = canvas.patch.getPointer();
        if (t_canvas* cnv = patchPtr ? patchPtr.get() : nullptr)
            canvas.pd->getMcp()->answerMarks.startAnswer(cnv); // what he did before this prompt is not this answer's
    }
    for (auto* o : selected)
        if (o) mcpAfter.anchors.emplace_back(o);
    // Night 2026-12-03: is the subject a widget that speaks on its own? (a talk line she asked in, or an ai.answer she selected)
    mcpAfter.subjectFacts.selectionIsAskableWidget = selectedWidgetTarget(selected).valid();
    mcpAfter.subjectFacts.pillDockedInWidget = mcpPillDocked && mcpWidgetFocus.active && mcpWidgetFocus.target.dock.docked;
    mcpAfter.subjectFacts.selectionIsAnswerWidget = selected.size() == 1 && selected[0] && mcp::isAnswerWidgetName(selected[0]->getType(false).data());
}

mcp::AnswerSubject CanvasMcpLayer::afterAnswerSubject() const
{
    auto facts = mcpAfter.subjectFacts;
    if (canvas.pd) {
        // an answer put on an ai.answer since the prompt went out: that widget is the answer, whichever box she asked about
        auto const spoke = canvas.pd->getMcp()->answerWidgetSpokeMs.load(std::memory_order_relaxed);
        facts.answerWidgetSpoke = spoke != 0 && spoke >= mcpAfter.sentMs;
    }
    return mcp::answerSubjectOf(facts);
}

void CanvasMcpLayer::closeAfterAnswer()
{
    auto const area = mcpAfter.drawn;
    mcpAfter = {};
    if (!area.isEmpty())
        canvas.repaint(area.expanded(8));
    repaintCanvasView();
}

bool CanvasMcpLayer::afterAnswerLive() const
{
    return mcp::afterAnswerLive(mcpAfter.shown, mcpAfter.sentMs, mcp::answerNowMs(), !mcpAfter.drawn.isEmpty());
}

Object* CanvasMcpLayer::liveObjectOf(void const* box) const
{
    if (!box)
        return nullptr;
    for (auto* o : canvas.objects)
        if (o && o->getPointer() == box)
            return o;
    return nullptr;
}

// The engine's marks of this answer, kept only for boxes that are still on this canvas and still read as the AI left them (a box the
// artist edited since is left out); their Objects resolved once, and the bubble's rows fitted once. Message thread, outside paint.
void CanvasMcpLayer::refreshAfterAnswer()
{
    mcpAfter.marks.clear();
    mcpAfter.markObjs.clear();
    if (canvas.pd) {
        auto patchPtr = canvas.patch.getPointer();
        t_canvas* cnv = patchPtr ? patchPtr.get() : nullptr;
        if (cnv) {
            for (auto const& m : canvas.pd->getMcp()->answerMarks.since(cnv, mcpAfter.sentMs)) {
                auto* o = liveObjectOf(m.box);
                if (!o || !o->gui)
                    continue;
                if (mcp::talkline_detail::oneLine(o->gui->getText().toString().toStdString()) != m.after)
                    continue;
                mcpAfter.marks.push_back(m);
                mcpAfter.markObjs.emplace_back(o);
            }
        }
    }
    mcpAfter.rows = mcp::answerRows(mcpAfter.marks, mcpAfter.work, mcpAfter.provenMs > 0 ? mcpAfter.provenMs : INT64_MIN, mcpAfter.provenLine.toStdString());
    if (mcpAfter.rows.empty() && mcpAfter.sentence.isNotEmpty())
        mcpAfter.rows.push_back({ mcpAfter.sentence.toStdString(), false });
    mcpAfter.keys = mcp::answerKeysShown(mcpAfter.work, mcpAfter.marks.size());
    // The bubble reads at 13.5 px: a row wraps at words (never a word cut) to at most two lines; the tick sits on a row's first line.
    mcpAfter.lines.clear();
    float widest = 0.0f;
    bool anyTick = false;
    auto const measure = [](std::string const& s) { return textWidthOf(kBold, mcp::kBubbleTextPx, juce::String::fromUTF8(s.c_str())); };
    for (auto const& r : mcpAfter.rows) {
        auto const wrapped = mcp::wrapWords(r.text, mcp::kBubbleTextMaxW, mcp::kBubbleLinesPerRow, measure);
        for (std::size_t k = 0; k < wrapped.size(); ++k) {
            widest = std::max(widest, measure(wrapped[k]));
            mcpAfter.lines.push_back({ juce::String::fromUTF8(wrapped[k].c_str()), r.tick && k == 0 });
        }
        anyTick = anyTick || r.tick;
    }
    mcpAfter.bubbleW = std::max(96.0f, widest + 2.0f * mcp::kBubblePadX + (anyTick ? mcp::kBubbleTickRoom : 0.0f));
    mcpAfter.placedFor = {}; // the view's size changed: its place is found again at the next paint
}

// What his view must stand beside. Canvas component coordinates, the same space the tags, the washes and the boxes are drawn in.
void CanvasMcpLayer::collectAnswerScene(std::vector<mcp::TalkRect>& overlays, std::vector<mcp::TalkRect>& boxes) const
{
    for (auto* ob : canvas.objects) {
        if (!ob)
            continue;
        auto const b = ob->getBounds().reduced(Object::margin);
        boxes.push_back({ static_cast<float>(b.getX()), static_cast<float>(b.getY()), static_cast<float>(b.getWidth()), static_cast<float>(b.getHeight()) });
    }
    if (!canvas.pd)
        return;
    auto& session = canvas.pd->getMcp()->session;
    float const ox = static_cast<float>(canvas.canvasOrigin.x), oy = static_cast<float>(canvas.canvasOrigin.y);
    auto const add = [&overlays](float x, float y, float w, float h) {
        if (w > 0.0f && h > 0.0f)
            overlays.push_back({ x, y, w, h });
    };
    bool const showTags = shouldShowAIAnnotations(), showRegions = shouldShowAIRegions(), showGhosts = shouldShowAIGhosts();
    AnnotationScene scene;
    if ((showTags && !session.getMcpAnnotations(overlayKey()).empty()) || showRegions)
        scene = buildAnnotationScene(); // her boxes and the regions' name bands (a band has no owner)

    if (showTags) { // the tags exactly where they are drawn and clicked (the one frame function)
        auto const anns = session.getMcpAnnotations(overlayKey());
        for (std::size_t i = 0; i < anns.size(); ++i) {
            if (anns[i].text.isEmpty() && anns[i].title.isEmpty())
                continue;
            auto const tag = getAnnotationFrame(i, scene).tag;
            if (!tag.isEmpty())
                add(tag.getX(), tag.getY(), tag.getWidth(), tag.getHeight());
        }
    }
    if (showRegions) { // the wash of each region (its boxes' union, padded: the same rectangles as the paint) and every name band
        auto const regions = session.getMcpRegions(overlayKey());
        std::vector<mcp::ApprovalRect> members;
        for (auto const& r : regions) {
            if (r.targetIds.size() == 0) {
                add(ox + r.x, oy + r.y, r.w, r.h);
                continue;
            }
            juce::Rectangle<int> bounds;
            bool any = false;
            for (int pass = 0; pass < 2 && !any; ++pass) // comments are left out of the bounds, unless the region is nothing but comments
                for (auto const& tid : r.targetIds) {
                    auto* obj = findObjectByStableId(tid);
                    if (!obj || (pass == 0 && obj->getType(false) == "comment"))
                        continue;
                    bounds = any ? bounds.getUnion(obj->getObjectBounds()) : obj->getObjectBounds();
                    any = true;
                }
            if (any)
                members.push_back({ bounds.getX(), bounds.getY(), bounds.getWidth(), bounds.getHeight() });
        }
        for (auto const& rc : mcp::aiRegionRects(members))
            add(ox + static_cast<float>(rc.x), oy + static_cast<float>(rc.y), static_cast<float>(rc.w), static_cast<float>(rc.h));
        for (std::size_t k = 0; k < scene.owners.size(); ++k)
            if (!scene.owners[k])
                add(ox + scene.obstacles[k].x, oy + scene.obstacles[k].y, scene.obstacles[k].w, scene.obstacles[k].h);
    }
    if (showGhosts) { // a ghost box, or the box around a ghost wire
        for (auto const& g : session.getMcpGhosts(overlayKey())) {
            if (g.kind == 0) {
                add(ox + g.x, oy + g.y, g.w > 0 ? g.w : 120.0f, g.h > 0 ? g.h : 22.0f);
            } else {
                float const x0 = std::min(g.x1, g.x2) - 4.0f, y0 = std::min(g.y1, g.y2) - 4.0f;
                add(ox + x0, oy + y0, std::abs(g.x2 - g.x1) + 8.0f, std::abs(g.y2 - g.y1) + 8.0f);
            }
        }
    }
}

// The hash of everything collectAnswerScene reads, without building a rectangle: when it changes the view stands somewhere else.
std::uint64_t CanvasMcpLayer::answerSceneSignature() const
{
    auto h = mcp::aiHashSeed;
    for (auto* ob : canvas.objects) {
        if (!ob)
            continue;
        auto const b = ob->getBounds();
        h = mcp::aiHashMix(h, b.getX());
        h = mcp::aiHashMix(h, b.getY());
        h = mcp::aiHashMix(h, b.getWidth());
        h = mcp::aiHashMix(h, b.getHeight());
    }
    h = mcp::aiHashMix(h, canvas.canvasOrigin.x);
    h = mcp::aiHashMix(h, canvas.canvasOrigin.y);
    if (!canvas.pd)
        return h;
    auto& session = canvas.pd->getMcp()->session;
    h = mcp::aiHashMix(h, (shouldShowAIAnnotations() ? 1 : 0) | (shouldShowAIRegions() ? 2 : 0) | (shouldShowAIGhosts() ? 4 : 0));
    for (auto const& a : session.getMcpAnnotations(overlayKey())) {
        h = mcp::aiHashMix(h, a.x);
        h = mcp::aiHashMix(h, a.y);
        h = mcp::aiHashMix(h, a.text.length());
        h = mcp::aiHashMix(h, a.title.length()); // a card is taller and wider than a plain tag (night 2026-12-03)
        h = mcp::aiHashMix(h, a.measured);
        h = mcp::aiHashMix(h, a.lifeS > 0.0 ? 1 : 0);
        h = mcp::aiHashMix(h, a.targetId.hashCode());
        h = mcp::aiHashMix(h, a.targetIds.size());
    }
    for (auto const& r : session.getMcpRegions(overlayKey())) {
        h = mcp::aiHashMix(h, r.x);
        h = mcp::aiHashMix(h, r.y);
        h = mcp::aiHashMix(h, r.w);
        h = mcp::aiHashMix(h, r.h);
        h = mcp::aiHashMix(h, r.title.length());
        h = mcp::aiHashMix(h, r.targetIds.size());
    }
    for (auto const& g : session.getMcpGhosts(overlayKey())) {
        h = mcp::aiHashMix(h, g.kind);
        for (float const v : { g.x, g.y, g.w, g.h, g.x1, g.y1, g.x2, g.y2 })
            h = mcp::aiHashMix(h, v);
    }
    return h;
}

bool CanvasMcpLayer::isPointOverAfterAnswer(juce::Point<int> canvasPt) const
{
    if (!afterAnswerLive() || (mcpSelectionPill && mcpSelectionPill->isVisible()))
        return false;
    auto const p = canvasPt.toFloat();
    return (!mcpAfter.quiet && mcpAfter.geo.tab.contains(p.x, p.y)) || mcpAfter.geo.head.contains(p.x, p.y) || (!mcpAfter.quiet && mcpAfter.geo.bubble.contains(p.x, p.y)); // a quiet view is the head only
}

bool CanvasMcpLayer::handleAfterAnswerClick(juce::Point<int> canvasPt)
{
    if (!isPointOverAfterAnswer(canvasPt))
        return false;
    auto const p = canvasPt.toFloat();
    auto const key = mcp::answerKeyAt(mcpAfter.geo.tab, p.x, p.y);
    if (key == mcp::AnswerKey::None) {
        if (!mcpAfter.keys || mcpAfter.quiet) closeAfterAnswer(); // a pure explanation (or a quiet view beside a widget) has no keys: a click on his head or bubble is how it goes away
        return true; // the head and the bubble swallow the click (no box under them)
    }

    // What she asked about, as it is NOW: the prompt's boxes that still exist plus the boxes he changed (a retype recreates a box; the
    // mark follows it). Nothing left = nothing is sent and her selection stays as it is.
    SmallArray<Object*> subject;
    auto addOnce = [&subject](Object* o) {
        if (o && !subject.contains(o)) subject.add(o);
    };
    for (auto const& a : mcpAfter.anchors)
        addOnce(a.getComponent());
    for (auto const& m : mcpAfter.markObjs)
        addOnce(m.getComponent());

    switch (key) {
    case mcp::AnswerKey::Keep:
        closeAfterAnswer(); // kept: his marks go, the boxes stay as they are
        return true;
    case mcp::AnswerKey::No:
    case mcp::AnswerKey::Another: {
        if (subject.empty() || !canvas.pd)
            return true; // nothing to point at: no prompt about "here"
        auto* bridge = canvas.pd->getMcp()->getMCPBridge();
        if (!bridge || !bridge->isRunning())
            return true;
        juce::StringArray ids;
        auto patchPtr = canvas.patch.getPointer();
        t_canvas* cnv = patchPtr ? patchPtr.get() : nullptr;
        for (auto* o : subject) {
            if (auto* ptr = o->getPointer()) {
                auto tid = canvas.pd->getMcp()->getStableId(ptr);
                if (tid.isEmpty() && cnv) tid = canvas.pd->getMcp()->getOrAdoptStableId(cnv, ptr);
                if (tid.isNotEmpty()) ids.add(tid);
            }
        }
        if (ids.isEmpty())
            return true;
        closeAfterAnswer();
        armAfterAnswer(subject);
        bridge->sendSelectionPrompt(mcp::answerKeyPrompt(key), ids, bridge->isPillDeepLane()); // no selection change on her canvas
        return true;
    }
    case mcp::AnswerKey::Words: {
        if (subject.empty())
            return true;
        // the pill is an edit-mode thing: a locked (or presentation) canvas opens for it and goes back when she sends or leaves,
        // the way a widget's chip does (restoreRunMode)
        bool const wasLocked = getValue<bool>(canvas.locked);
        bool const wasPresentation = getValue<bool>(canvas.presentationMode);
        bool const stayInRun = playActive(); // fork night C: in Play the pill opens in Run
        if (wasPresentation) {
            canvas.presentationMode = false;
            canvas.presentationMode.getValueSource().sendChangeMessage(true);
        }
        if (wasLocked && !stayInRun) {
            canvas.locked = false;
            canvas.locked.getValueSource().sendChangeMessage(true);
        }
        closeAfterAnswer();
        canvas.deselectAll();
        for (auto* o : subject)
            canvas.setSelected(o, true);
        mcpPlaySelect = stayInRun;
        mcpSelectionPillHideUntil = 0;
        mcpPillRequested = true;
        updateSelectionPill();
        if (mcpSelectionPill && mcpSelectionPill->isVisible()) {
            mcpWidgetFocus = { wasLocked || wasPresentation, wasLocked, wasPresentation, nullptr, {} };
            mcpSelectionPill->grabKeyboardFocus();
        } else {
            mcpWidgetFocus = { true, wasLocked, wasPresentation, nullptr, {} };
            restoreRunMode();
            if (mcpPlaySelect) {
                mcpPlaySelect = false;
                canvas.deselectAll();
            }
        }
        return true;
    }
    default:
        return true;
    }
}

// ── the talk line ────────────────────────────────────────────────────────────────────────────────────────────────────────

void CanvasMcpLayer::layoutTalkLine(int pillW, SmallArray<Object*> const& selected)
{
    mcpAlphiLastLine = sharedLastLine(); // a line that came while this canvas had no pill, or before this tab existed
    if (mcpPillDocked) {
        mcpTalkChip = mcpPillSubject; // the widget's own subject ("9 notes:"), shown, never sent
    } else {
        std::string first;
        if (selected.size() == 1 && selected[0] && selected[0]->gui)
            first = selected[0]->gui->getText().toString().toStdString();
        mcpTalkChip = juce::String::fromUTF8(mcp::selectionChipLabel(static_cast<std::size_t>(selected.size()), first).c_str());
    }
    float const chipTextW = mcpTalkChip.isEmpty() ? 0.0f : textWidthOf(kBold, mcp::kTalkChipTextPx, mcpTalkChip);
    float const spellTextW = mcpPillSpell.isEmpty() ? 0.0f : textWidthOf(kBold, mcp::kTalkChipTextPx, mcpPillSpell); // the toy box's card
    mcpTalkLayout = mcp::talkLineLayout(static_cast<float>(pillW), chipTextW, static_cast<float>(pillLaneChipW - 6), spellTextW);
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
        nanovg::nvgRoundedRect(nvg, x0 - 1.0f, y0 - 1.0f, w + 2.0f, h + 2.0f, r + 1.0f); // outer edge 2 px out: inside the animator's 3 px room
        mcpai::strokeOutline(nvg, mcp::aiYellow, 2.5f);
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

    // the toy box's spell chip: white, a 1.5 px ink edge, Alphi's blue square, the card's name in bold, a small x (a click takes it out)
    if (L.spellW > 0.0f) {
        float const cy = midY - mcp::kTalkChipH * 0.5f;
        float const sx = x0 + L.spellX;
        roundRect(nvg, sx, cy, L.spellW, mcp::kTalkChipH, mcp::kTalkChipH * 0.5f, kWhite, mcp::aiInk, 1.5f);
        float const mx = sx + mcp::kTalkChipPadX;
        nanovg::nvgBeginPath(nvg);
        nanovg::nvgRect(nvg, mx, midY - mcp::kTalkSpellMark * 0.5f, mcp::kTalkSpellMark, mcp::kTalkSpellMark);
        nanovg::nvgFillColor(nvg, mcpai::colour(mcp::aiBlue));
        nanovg::nvgFill(nvg);
        float const tx = mx + mcp::kTalkSpellMark + 4.0f;
        float const xr = sx + L.spellW - mcp::kTalkChipPadX; // the x's right edge
        float const room = std::max(0.0f, xr - mcp::kTalkSpellXW - 4.0f - tx);
        text(nvg, kBold, mcp::kTalkChipTextPx, tx, midY + 0.5f, fitTo(kBold, mcp::kTalkChipTextPx, mcpPillSpell, room), mcpai::colour(mcp::aiInk));
        float const xc = xr - mcp::kTalkSpellXW * 0.5f;
        nanovg::nvgBeginPath(nvg);
        nanovg::nvgMoveTo(nvg, xc - 3.0f, midY - 3.0f);
        nanovg::nvgLineTo(nvg, xc + 3.0f, midY + 3.0f);
        nanovg::nvgMoveTo(nvg, xc + 3.0f, midY - 3.0f);
        nanovg::nvgLineTo(nvg, xc - 3.0f, midY + 3.0f);
        mcpai::strokeOutline(nvg, mcp::aiInk, 1.5f);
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
            static float const alphiW = textWidthOf(kBold, mcp::kTalkTextPx, "Alphi:");
            x += alphiW + 6.0f;
            float const sentenceRoom = std::max(0.0f, x0 + L.textRight - x);
            if (sentenceRoom != mcpTalkFitRoom || mcpTalkFitSrc != mcpAlphiLastLine) { // fitted once per sentence and room, not per frame
                mcpTalkFitOut = fitTo(kSemi, mcp::kTalkTextPx, mcpAlphiLastLine, sentenceRoom);
                mcpTalkFitSrc = mcpAlphiLastLine;
                mcpTalkFitRoom = sentenceRoom;
            }
            auto const& shown = mcpTalkFitOut;
            text(nvg, kSemi, mcp::kTalkTextPx, x, midY + 0.5f, shown, mcpai::colour(mcp::aiInk, alpha));
        } else if (room > 40.0f) {
            text(nvg, kSemi, mcp::kTalkTextPx, x, midY + 0.5f, fitTo(kSemi, mcp::kTalkTextPx, "click, say what to do", room),
                mcpai::colour(kMuted, alpha));
        }
    }

    // quick / deep: one click flips the lane (inverted while deep); a narrow dock has none
    if (L.hasLane) {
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

    // the Enter keycap: white, ink edge, a 2 px block under it; a very narrow dock has none (Enter on the keyboard still sends)
    if (L.hasEnter) {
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
    // Whenever it draws nothing, nothing of it stays clickable (afterAnswerLive reads `drawn`).
    auto bail = [this] {
        mcpAfter.geo = {};
        mcpAfter.drawn = {};
    };
    if (!mcpAfter.shown || (mcpSelectionPill && mcpSelectionPill->isVisible()))
        return bail();
    if (mcp::answerNowMs() - mcpAfter.sentMs > mcp::kAnswerWaitMs) // an old view that nobody answered: gone (no timer: the next paint)
        return bail();
    if (mcpAfter.lines.empty())
        return bail();

    // the anchor: the selection she asked about plus the boxes he marked (resolved once, in refreshAfterAnswer: no scan here)
    juce::Rectangle<int> anchor;
    auto addBox = [&anchor](Object const* o) {
        if (!o) return;
        auto const b = o->getBounds().reduced(Object::margin);
        anchor = anchor.isEmpty() ? b : anchor.getUnion(b);
    };
    for (auto const& a : mcpAfter.anchors)
        addBox(a.getComponent());
    for (auto const& m : mcpAfter.markObjs)
        addBox(m.getComponent());
    if (anchor.isEmpty())
        return bail();

    NVGScopedState scoped(nvg);
    juce::Rectangle<int> drawn;

    // the marks on the boxes: the old text struck through ("2400 was"), his new boxes dashed "new, Alphi's"
    for (std::size_t i = 0; i < mcpAfter.marks.size() && i < mcpAfter.markObjs.size(); ++i) {
        auto const& m = mcpAfter.marks[i];
        auto* o = mcpAfter.markObjs[i].getComponent();
        if (!o) { // plugdata recreated the box's component (a message box after its first layout): find it again, once
            o = liveObjectOf(m.box);
            mcpAfter.markObjs[i] = o;
        }
        if (!o)
            continue;
        auto const b = o->getBounds().reduced(Object::margin).toFloat();
        float const midY = b.getCentreY();
        if (m.kind == mcp::AnswerMarkKind::New) {
            // dashed = his idea, not kept yet (alphi-style.md 5): dashes drawn as segments (the same on every renderer)
            float const x0 = b.getX() - 4.0f, y0 = b.getY() - 4.0f, x1 = b.getRight() + 4.0f, y1 = b.getBottom() + 4.0f;
            nanovg::nvgBeginPath(nvg);
            auto dashes = [nvg](float ax, float ay, float bx, float by) {
                float const len = std::hypot(bx - ax, by - ay);
                for (float t = 0.0f; t < len; t += 7.0f) {
                    float const e = std::min(len, t + 4.0f);
                    nanovg::nvgMoveTo(nvg, ax + (bx - ax) * t / len, ay + (by - ay) * t / len);
                    nanovg::nvgLineTo(nvg, ax + (bx - ax) * e / len, ay + (by - ay) * e / len);
                }
            };
            dashes(x0, y0, x1, y0);
            dashes(x1, y0, x1, y1);
            dashes(x1, y1, x0, y1);
            dashes(x0, y1, x0, y0);
            mcpai::strokeOutline(nvg, mcp::aiBlue, 1.6f);
            static juce::String const label("new, Alphi's");
            static float const labelW = textWidthOf(kBold, 10.5f, label);
            text(nvg, kBold, 10.5f, b.getRight() + 10.0f, midY, label, mcpai::colour(mcp::aiBlue));
            drawn = drawn.getUnion(juce::Rectangle<float>(b.getX() - 4.0f, b.getY() - 4.0f, b.getWidth() + 20.0f + labelW, b.getHeight() + 8.0f).getSmallestIntegerContainer());
        } else {
            auto const old = juce::String::fromUTF8(mcp::beforeTail(m.before, m.after).c_str());
            float const x = b.getRight() + 12.0f;
            float const ow = textWidthOf(kSemi, 11.0f, old); // cached by the shim (one key per text)
            text(nvg, kSemi, 11.0f, x, midY, old, mcpai::colour(mcp::aiRed));
            nanovg::nvgBeginPath(nvg);
            nanovg::nvgMoveTo(nvg, x - 1.0f, midY + 0.5f);
            nanovg::nvgLineTo(nvg, x + ow + 1.0f, midY + 0.5f);
            mcpai::strokeOutline(nvg, mcp::aiRed, 1.5f);
            text(nvg, kSemi, 10.5f, x + ow + 6.0f, midY, "was", mcpai::colour(kMuted));
            drawn = drawn.getUnion(juce::Rectangle<float>(x - 2.0f, midY - 9.0f, ow + 36.0f, 18.0f).getSmallestIntegerContainer());
        }
    }

    auto const& lines = mcpAfter.lines;
    // his view stands BESIDE the boxes she asked about, the marks' words, the AI's tags, regions, ghosts and every box (never over one:
    // mcp::placeAfterAnswer). The place is found again only when the subject or the scene changed (the boxes are not scanned per frame).
    auto const reach = drawn.isEmpty() ? anchor : anchor.getUnion(drawn.withY(anchor.getY()).withHeight(anchor.getHeight()));
    auto const sig = answerSceneSignature();
    // Night 2026-12-03: a widget that speaks on its own (talk line, ai.answer) is the subject: no bubble, no keys, the head only, looking at it
    auto const parts = mcp::afterAnswerParts(afterAnswerSubject(), mcpAfter.keys, mcpAfter.marks.size());
    bool const quiet = !parts.bubble;
    mcpAfter.quiet = quiet;
    if (reach != mcpAfter.placedFor || sig != mcpAfter.placedSig || quiet != mcpAfter.placedQuiet) {
        if (!mcpAfter.drawn.isEmpty() && !mcpAfter.placedFor.isEmpty()) // the old place is left: the area it drew is painted again once this render is over
            repaintAfterRender(mcpAfter.drawn.expanded(8));
        mcpAfter.placedFor = reach;
        mcpAfter.placedSig = sig;
        mcpAfter.placedQuiet = quiet;
        std::vector<mcp::TalkRect> overlays, boxes;
        collectAnswerScene(overlays, boxes);
        mcpAfter.placed = mcp::placeAfterAnswer({ static_cast<float>(reach.getX()), static_cast<float>(reach.getY()), static_cast<float>(reach.getWidth()),
                                                    static_cast<float>(reach.getHeight()) },
            overlays, boxes, quiet ? mcp::kHeadW : mcpAfter.bubbleW, quiet ? 1 : lines.size(), parts.keys);
    }
    auto const geo = mcpAfter.placed;
    mcpAfter.geo = geo;

    // bubble: BLUE, r10, the tail pointing down at his antenna (not while a widget speaks: the head only)
    auto const& bb = geo.bubble;
    if (parts.bubble) {
        roundRect(nvg, bb.x, bb.y, bb.w, bb.h, 10.0f, mcp::aiBlue, mcp::aiBlue, 0.0f);
        float const tailX = geo.head.x + geo.head.w * 0.5f;
        nanovg::nvgBeginPath(nvg);
        nanovg::nvgMoveTo(nvg, tailX - 6.0f, bb.y + bb.h - 0.5f);
        nanovg::nvgLineTo(nvg, tailX + 6.0f, bb.y + bb.h - 0.5f);
        nanovg::nvgLineTo(nvg, tailX, bb.y + bb.h + mcp::kBubbleTail);
        nanovg::nvgClosePath(nvg);
        nanovg::nvgFillColor(nvg, mcpai::colour(mcp::aiBlue));
        nanovg::nvgFill(nvg);
        for (std::size_t i = 0; i < lines.size(); ++i) {
            float const ry = bb.y + mcp::kBubblePadY + (static_cast<float>(i) + 0.5f) * mcp::kBubbleRowH;
            text(nvg, kBold, mcp::kBubbleTextPx, bb.x + mcp::kBubblePadX, ry + 0.5f, lines[i].text, mcpai::colour(kField));
            if (lines[i].tick)
                drawTick(nvg, bb.x + bb.w - 16.0f, ry);
        }
    }

    drawHead(nvg, geo.head);

    // the yellow tab: keep / no / another / words (only where there is something to keep: not after a pure explanation)
    auto const& tb = geo.tab;
    if (parts.keys && tb.w > 0.0f) {
        roundRect(nvg, tb.x, tb.y, tb.w, tb.h, 3.0f, mcp::aiYellow, mcp::aiInk, 2.0f);
        for (int i = 0; i < mcp::kTabKeys; ++i) {
            auto const kr = mcp::answerKeyRect(tb, i);
            roundRect(nvg, kr.x, kr.y + 2.0f, kr.w, kr.h - 2.0f, 2.0f, mcp::aiInk, mcp::aiInk, 0.0f);
            roundRect(nvg, kr.x, kr.y, kr.w, kr.h - 2.0f, 2.0f, kField, mcp::aiInk, 1.5f);
            drawKeyGlyph(nvg, static_cast<mcp::AnswerKey>(i + 1), kr.x + kr.w * 0.5f, kr.y + (kr.h - 2.0f) * 0.5f);
        }
    }

    drawn = drawn.getUnion(toInt(geo.head).expanded(4, 16));
    if (parts.bubble)
        drawn = drawn.getUnion(toInt(bb).expanded(2, 12));
    if (parts.keys && tb.w > 0.0f)
        drawn = drawn.getUnion(toInt(tb).expanded(4));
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
