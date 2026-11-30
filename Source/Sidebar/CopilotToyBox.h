/*
 // Copyright (c) 2026 PlugData MCP Team
 // For information on usage and redistribution, and for a DISCLAIMER OF ALL
 // WARRANTIES, see the file, "LICENSE.txt," in this distribution.
 */
// THE TOY BOX (plan faces-like-midi5 M1; pictures v47 the deck, v57 "the toy box gives, the patch keeps"): one row of spell cards at the top
// of the Copilot panel's widgets tab, above the widget cards. Included by CopilotPanel.h. Message thread only.
//
// The cards are the MCP server's (data/cards.json, sent as /chat/cards; MCPBridge::getToyCards, Mcp/McpToyBox.h): this file keeps no list of
// its own. Without them (no server, an older one) the row says so in one grey line. The panel calls refresh() on its 2 Hz timer and when the
// tab shows; a new list (the bridge's revision moved) rebuilds the row.
//
// A card (v47): white, a 1.5 px ink edge with the hard ink block under it, its number in the top-left corner, Alphi's blue square in the
// top-right (his: the box COPIES out, v57), its sigil in the middle (the sigil word: dice, rings, kick, bars, blocks, eye, plus; another word
// a plain circle) and its title under it.
//   click   its one line shows under the row (again: it goes); the chosen card wears a yellow ring
//   drag    (after 4 px) the card leaves as a ghost (`spell <name>`, Mcp/McpToyDrag.h): let go on an ai.* widget = the widget gets it (it puts
//           a spell chip in its talk line); on a Pd box or the selection = the selection pill opens there with the spell chip; anywhere else
//           nothing. The card stays in the box either way.
#pragma once

#include <cmath>
#include <string>
#include <vector>

#include "Mcp/McpToyBox.h"
#include "Mcp/McpToyDrag.h"
#include "Sidebar/CopilotLook.h"

class CopilotToyBox final : public Component {
public:
    static constexpr int headerH = 22;
    static constexpr int lineH = 34;
    static constexpr int bottomPad = 6;

    explicit CopilotToyBox(PluginEditor* e)
        : editor(e)
    {
        setMouseCursor(MouseCursor::PointingHandCursor);
    }

    ~CopilotToyBox() override
    {
        if (dragging)
            mcp::toyDragCancel();
    }

    // The bridge's cards again when its revision moved. True when the row changed (the panel lays out again: the height may differ).
    bool refresh(MCPBridge* bridge)
    {
        unsigned const rev = bridge ? bridge->toyCardsRevision() : 0u;
        if ((bridge == lastBridge && rev == lastRev) || dragging)
            return false; // (never under a card in her hand: the next tick after the drop reads it)
        lastBridge = bridge;
        lastRev = rev;
        auto fresh = bridge ? bridge->getToyCards() : std::vector<mcp::toybox::Card> {};
        if (fresh == cards)
            return false;
        cards = std::move(fresh);
        shown = -1;
        pressed = -1;
        layout();
        repaint();
        return true;
    }

    // The height the row wants at `width`: the header, the cards (or the grey line without them), the line under them.
    int getWantedHeight(int width) const
    {
        if (cards.empty())
            return headerH + lineH;
        auto const row = mcp::toybox::rowLayout(static_cast<float>(width), cards.size(), static_cast<float>(headerH));
        return headerH + static_cast<int>(std::ceil(row.front().h)) + 3 + lineH + bottomPad;
    }

    void resized() override { layout(); }

    void paint(Graphics& g) override
    {
        g.setFont(Fonts::getDefaultFont().withHeight(mcp::aiHintSize));
        g.setColour(copilotlook::grey());
        auto const side = static_cast<int>(mcp::toybox::kSidePad);
        g.drawText("spells", Rectangle<int>(side, 0, getWidth() - 2 * side, headerH), Justification::centredLeft, false);
        if (cards.empty()) {
            g.drawFittedText("the spell cards come with Alphi (not connected yet)", Rectangle<int>(side, headerH, getWidth() - 2 * side, lineH), Justification::topLeft, 2, 1.0f);
            return;
        }
        for (std::size_t i = 0; i < row.size() && i < cards.size(); ++i)
            paintCard(g, cards[i], i, row[i]);
        paintLine(g);
    }

    void mouseMove(MouseEvent const& e) override
    {
        int const at = mcp::toybox::cardAt(row, e.position.x, e.position.y);
        if (at != hovered) {
            hovered = at;
            repaint();
        }
    }

    void mouseExit(MouseEvent const&) override
    {
        if (hovered != -1) {
            hovered = -1;
            repaint();
        }
    }

    void mouseDown(MouseEvent const& e) override
    {
        dragging = false;
        pressed = (e.mods.isLeftButtonDown() && !e.mods.isPopupMenu()) ? mcp::toybox::cardAt(row, e.position.x, e.position.y) : -1;
    }

    void mouseDrag(MouseEvent const& e) override
    {
        if (pressed < 0 || pressed >= static_cast<int>(cards.size()) || !editor || !editor->pd)
            return;
        if (!dragging) {
            if (e.getDistanceFromDragStart() <= 4 || !mcp::toybox::spellStart(cards[static_cast<std::size_t>(pressed)], start))
                return;
            dragging = true;
            setMouseCursor(MouseCursor::DraggingHandCursor);
        }
        mcp::toyDragMove(*editor->pd, start, e.getScreenPosition());
    }

    void mouseUp(MouseEvent const& e) override
    {
        if (dragging) {
            dragging = false;
            pressed = -1;
            setMouseCursor(MouseCursor::PointingHandCursor);
            // last: the drop runs widget handlers (Lua) synchronously; nothing of this component is touched after it
            if (editor && editor->pd)
                mcp::toyDragDrop(*editor->pd, e.getScreenPosition());
            else
                mcp::toyDragCancel();
            return;
        }
        int const at = mcp::toybox::cardAt(row, e.position.x, e.position.y);
        if (at >= 0 && at == pressed) {
            shown = (shown == at) ? -1 : at; // a click: its one line shows (again: it goes)
            repaint();
        }
        pressed = -1;
    }

private:
    void layout()
    {
        row = mcp::toybox::rowLayout(static_cast<float>(getWidth()), cards.size(), static_cast<float>(headerH));
    }

    static Colour rgba(mcp::AiRgba c, float alpha = 1.0f) { return copilotlook::colour(c, alpha); }

    void paintCard(Graphics& g, mcp::toybox::Card const& card, std::size_t index, mcp::toybox::Rect const& r) const
    {
        auto const b = Rectangle<float>(r.x, r.y, r.w, r.h).reduced(1.0f, 1.0f).withTrimmedRight(2.0f).withTrimmedBottom(2.0f);
        bool const over = hovered == static_cast<int>(index);
        bool const chosen = shown == static_cast<int>(index);
        if (chosen) {
            g.setColour(rgba(mcp::aiYellow));
            g.drawRoundedRectangle(b.expanded(1.5f), 3.0f, 3.0f);
        }
        g.setColour(copilotlook::ink());
        g.fillRoundedRectangle(b.translated(2.0f, 2.0f), 2.5f); // the hard ink block under it (its thickness)
        g.setColour(Colours::white);
        g.fillRoundedRectangle(b, 2.5f);
        g.setColour(copilotlook::ink());
        g.drawRoundedRectangle(b, 2.5f, over ? 2.0f : 1.5f);
        float const corner = std::max(3.0f, std::round(b.getWidth() * 0.12f));
        g.setColour(rgba(mcp::aiBlue)); // Alphi's: the box copies out
        g.fillRect(b.getRight() - corner - 1.0f, b.getY() + 1.0f, corner, corner);

        float const small = juce::jlimit(6.0f, 9.0f, b.getWidth() * 0.19f);
        g.setFont(Fonts::getDefaultFont().withHeight(small));
        g.setColour(copilotlook::grey());
        g.drawText(String(mcp::toybox::numeral(index)), b.withTrimmedLeft(3.0f).withHeight(small + 3.0f).translated(0.0f, 2.0f), Justification::topLeft, false);

        float const titleH = juce::jlimit(7.0f, 11.0f, b.getWidth() * 0.22f);
        auto const titleArea = b.withTrimmedTop(b.getHeight() - titleH - 4.0f).withTrimmedBottom(2.0f);
        g.setFont(Fonts::getSemiBoldFont().withHeight(titleH));
        g.setColour(copilotlook::ink());
        g.drawFittedText(String::fromUTF8(card.title.c_str()), titleArea.toNearestInt(), Justification::centred, 1, 0.7f);

        auto const art = b.withTrimmedTop(small + 4.0f).withTrimmedBottom(titleH + 5.0f).reduced(b.getWidth() * 0.16f, 0.0f);
        paintSigil(g, card.sigil, art);
    }

    // The face of a card: circle, square, triangle, bar only (v47); ink, one colour where it means something.
    static void paintSigil(Graphics& g, std::string const& sigil, Rectangle<float> area)
    {
        float const s = std::min(area.getWidth(), area.getHeight());
        if (s < 6.0f)
            return;
        auto const c = area.getCentre();
        float const lw = std::max(1.0f, s * 0.07f);
        auto const ink = copilotlook::ink();
        auto const ground = [&](float y) {
            g.setColour(ink);
            g.fillRect(c.x - s * 0.45f, y, s * 0.9f, lw);
        };
        if (sigil == "dice") { // chance: a die on its corner, three paper pips
            Path d;
            d.addRectangle(-s * 0.3f, -s * 0.3f, s * 0.6f, s * 0.6f);
            d.applyTransform(AffineTransform::rotation(0.6f).translated(c.x, c.y));
            g.setColour(ink);
            g.fillPath(d);
            g.setColour(Colours::white);
            for (float k : { -1.0f, 0.0f, 1.0f })
                g.fillEllipse(c.x + k * s * 0.13f - s * 0.05f, c.y + k * s * 0.13f - s * 0.05f, s * 0.1f, s * 0.1f);
            g.setColour(rgba(mcp::aiYellow));
            g.fillEllipse(c.x + s * 0.28f, c.y - s * 0.42f, s * 0.12f, s * 0.12f);
        } else if (sigil == "rings") { // space: rings round a blue dot, a floor under them
            g.setColour(ink);
            g.drawEllipse(c.x - s * 0.36f, c.y - s * 0.36f, s * 0.72f, s * 0.72f, lw);
            g.drawEllipse(c.x - s * 0.22f, c.y - s * 0.22f, s * 0.44f, s * 0.44f, lw);
            g.setColour(rgba(mcp::aiBlue));
            g.fillEllipse(c.x - s * 0.09f, c.y - s * 0.09f, s * 0.18f, s * 0.18f);
            ground(c.y + s * 0.44f);
        } else if (sigil == "kick") { // kick: a yellow triangle over a ring of ink, a floor
            Path t;
            t.addTriangle(c.x - s * 0.16f, c.y - s * 0.46f, c.x + s * 0.16f, c.y - s * 0.46f, c.x, c.y - s * 0.22f);
            g.setColour(rgba(mcp::aiYellow));
            g.fillPath(t);
            g.setColour(ink);
            g.strokePath(t, PathStrokeType(std::max(1.0f, lw * 0.7f)));
            g.fillEllipse(c.x - s * 0.27f, c.y - s * 0.2f, s * 0.54f, s * 0.54f);
            g.setColour(Colours::white);
            g.fillEllipse(c.x - s * 0.09f, c.y - s * 0.02f, s * 0.18f, s * 0.18f);
            ground(c.y + s * 0.4f);
        } else if (sigil == "bars") { // tidy: a yellow bar, three ink bars in order
            g.setColour(rgba(mcp::aiYellow));
            g.fillRect(c.x - s * 0.4f, c.y - s * 0.38f, s * 0.16f, s * 0.76f);
            g.setColour(ink);
            g.drawRect(c.x - s * 0.4f, c.y - s * 0.38f, s * 0.16f, s * 0.76f, std::max(1.0f, lw * 0.6f));
            float const len[] = { 0.62f, 0.5f, 0.38f, 0.28f };
            for (int k = 0; k < 4; ++k)
                g.fillRect(c.x - s * 0.14f, c.y - s * 0.34f + static_cast<float>(k) * s * 0.2f, s * len[k], s * 0.1f);
        } else if (sigil == "blocks") { // arrange: blue blocks of three heights on a floor, a small yellow arrow
            g.setColour(rgba(mcp::aiBlue));
            g.fillRect(c.x - s * 0.36f, c.y - s * 0.02f, s * 0.2f, s * 0.24f);
            g.fillRect(c.x - s * 0.12f, c.y - s * 0.3f, s * 0.24f, s * 0.52f);
            g.fillRect(c.x + s * 0.16f, c.y - s * 0.12f, s * 0.2f, s * 0.34f);
            ground(c.y + s * 0.26f);
            Path a;
            a.addTriangle(c.x - s * 0.42f, c.y + s * 0.32f, c.x - s * 0.42f, c.y + s * 0.46f, c.x - s * 0.3f, c.y + s * 0.39f);
            g.setColour(rgba(mcp::aiYellow));
            g.fillPath(a);
        } else if (sigil == "eye") { // gem: an ink triangle with an eye, three coloured rays
            Path t;
            t.addTriangle(c.x, c.y - s * 0.38f, c.x + s * 0.38f, c.y + s * 0.3f, c.x - s * 0.38f, c.y + s * 0.3f);
            g.setColour(ink);
            g.strokePath(t, PathStrokeType(lw));
            g.fillEllipse(c.x - s * 0.07f, c.y + s * 0.02f, s * 0.14f, s * 0.14f);
            mcp::AiRgba const rays[] = { mcp::aiRed, mcp::aiYellow, mcp::aiBlue };
            for (int k = 0; k < 3; ++k) {
                g.setColour(rgba(rays[k]));
                g.drawLine(c.x + s * 0.07f, c.y + s * 0.09f, c.x + s * 0.46f, c.y - s * 0.1f + static_cast<float>(k) * s * 0.14f, std::max(1.0f, lw * 0.8f));
            }
        } else if (sigil == "plus") { // your own: a dashed ring with a plus (her own card, not written yet)
            g.setColour(copilotlook::grey());
            int const dashes = 16;
            for (int k = 0; k < dashes; k += 2) {
                float const a0 = MathConstants<float>::twoPi * static_cast<float>(k) / dashes;
                float const a1 = MathConstants<float>::twoPi * static_cast<float>(k + 1) / dashes;
                Path arc;
                arc.addCentredArc(c.x, c.y, s * 0.36f, s * 0.36f, 0.0f, a0, a1, true);
                g.strokePath(arc, PathStrokeType(std::max(1.0f, lw * 0.8f)));
            }
            g.fillRect(c.x - s * 0.16f, c.y - lw * 0.5f, s * 0.32f, lw);
            g.fillRect(c.x - lw * 0.5f, c.y - s * 0.16f, lw, s * 0.32f);
        } else { // a sigil this build does not know: a plain circle
            g.setColour(ink);
            g.drawEllipse(c.x - s * 0.3f, c.y - s * 0.3f, s * 0.6f, s * 0.6f, lw);
        }
    }

    // Under the row: the chosen card's one line, else what the cards do.
    void paintLine(Graphics& g) const
    {
        float const top = row.empty() ? static_cast<float>(headerH) : row.front().y + row.front().h + 4.0f;
        auto const side = static_cast<int>(mcp::toybox::kSidePad);
        auto const area = Rectangle<int>(side, static_cast<int>(top), getWidth() - 2 * side, lineH);
        g.setFont(Fonts::getDefaultFont().withHeight(mcp::aiHintSize));
        if (shown >= 0 && shown < static_cast<int>(cards.size())) {
            auto const& c = cards[static_cast<std::size_t>(shown)];
            g.setColour(copilotlook::ink());
            g.drawFittedText(String::fromUTF8(c.title.c_str()) + ": " + String::fromUTF8(c.line.c_str()), area, Justification::topLeft, 2, 1.0f);
        } else {
            g.setColour(copilotlook::grey());
            g.drawFittedText("click a card to read it; drag it onto a widget or your selection", area, Justification::topLeft, 2, 1.0f);
        }
    }

    PluginEditor* editor;
    MCPBridge* lastBridge = nullptr;
    unsigned lastRev = ~0u;
    std::vector<mcp::toybox::Card> cards;
    std::vector<mcp::toybox::Rect> row;
    int hovered = -1;
    int pressed = -1;
    int shown = -1;
    bool dragging = false;
    mcp::drag::Start start;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CopilotToyBox)
};
