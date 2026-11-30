/*
 // Copyright (c) 2026 PlugData MCP Team
 // For information on usage and redistribution, and for a DISCLAIMER OF ALL
 // WARRANTIES, see the file, "LICENSE.txt," in this distribution.
*/

// THE TOY BOX (plan faces-like-midi5 M1, 2026-11-30; pictures v47 the deck, v57 "the toy box gives, the patch keeps" in
// docs/research/ai-midi-face-v5/ of the MCP repo): the parts that need neither Pd nor JUCE (Tests/mcp/toy_box_test.cpp, through
// scripts/test-bridge-safety.sh). The GUI is Source/Sidebar/CopilotToyBox.h (the row of cards in the Copilot panel's widgets tab) and
// mcp::toyDrag* in Source/Mcp/CanvasMcpPlay.cpp (the ghost and the drop, through the thing drag of docs/mcp-bridge/THING-DRAG.md).
//
// The cards are the MCP server's (data/cards.json, the one source): it sends them after every handshake to a bridge with the capability
// `toy_box` as
//
//   /chat/cards <json>   { "version": 1, "cards": [ { "name": "space", "title": "space", "line": "...", "sigil": "rings" }, ... ] }
//
// a verb of the chat domain (state only: no chat line). parseCards reads that text: at most kMaxBytes, at most kMaxCards cards; a card
// whose name is no slug, or whose title, line or sigil break their rule, is skipped (one problem line each), never half a card. A text
// that is no such object at all answers ok = false (the bridge then keeps the cards it had).
//
// Playing a card (v47: "drop it on a selection: the card works only there"):
//   - let go on an ai.* widget: the thing drag's `drop <target> spell <name> <x> <y> <source>` on `ai-drop`, source = kSource (the box is
//     no Pd object: an address no object has). A widget that takes it puts a spell chip in its talk line and answers `took`; nothing
//     comes back to the box: the card stays in the box either way (a copy, v57).
//   - let go on a Pd box, or inside the frame of the canvas selection: the selection pill opens there with the spell chip; Enter sends
//     the words (or, with none, kNoWordsPrompt + the name) with `chips [{"kind":"spell","name":...}]` after the ids (spellChipsJson).
//   - a click: the card's one line shows under the row.

#pragma once

#include "McpRackJson.h"
#include "McpThingDrag.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace mcp::toybox {

inline constexpr std::size_t kMaxBytes = 8 * 1024;
inline constexpr std::size_t kMaxCards = 12;
inline constexpr std::size_t kNameMax = 32;  // = the thing drag's id (drag::kIdChars) and the server's slug rule
inline constexpr std::size_t kTitleMax = 32;
inline constexpr std::size_t kLineMax = 120;
inline constexpr std::size_t kSigilMax = 16;
// The box's address on `ai-drop` (the `source` of its drops). No Pd object lives this low in memory, so no widget mistakes a drop of
// the box for one of its own; widgets only echo it in `took`.
inline constexpr std::uint64_t kSource = 0x70b0c5;
inline constexpr char const* kKind = "spell";
inline constexpr char const* kNoWordsPrompt = "play the card ";

struct Card {
    std::string name;  // the slug of data/cards.json: the drag's id and the chip's name
    std::string title; // the word on the card's face
    std::string line;  // its one-line description (shown on a click)
    std::string sigil; // the word of its face (dice, rings, kick, bars, blocks, eye, plus); another word draws a plain circle
    bool operator==(Card const& o) const { return name == o.name && title == o.title && line == o.line && sigil == o.sigil; }
    bool operator!=(Card const& o) const { return !(*this == o); }
};

struct Parsed {
    bool ok = false;                   // the text was a cards object (version 1, a list); false: keep what was there
    std::vector<Card> cards;           // the good cards, in order
    std::vector<std::string> problems; // one line per skipped card, or the reason the whole text was refused
};

// a card's name: [a-z][a-z0-9-]*, 1..kNameMax
inline bool nameOk(std::string_view s)
{
    if (s.empty() || s.size() > kNameMax || !(s[0] >= 'a' && s[0] <= 'z')) return false;
    for (char const c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
    return true;
}

// a sigil word: a slug of at most kSigilMax
inline bool sigilOk(std::string_view s)
{
    return s.size() <= kSigilMax && nameOk(s);
}

// printable ASCII (blank included), 1..maxChars
inline bool printableOk(std::string_view s, std::size_t maxChars)
{
    if (s.empty() || s.size() > maxChars) return false;
    for (char const c : s) {
        auto const u = static_cast<unsigned char>(c);
        if (u < 0x20 || u > 0x7e) return false;
    }
    return true;
}

namespace detail {
inline bool text(rackjson::Value const& obj, char const* key, std::string& out)
{
    auto const* v = obj.find(key);
    if (!v || v->kind != rackjson::Value::Kind::String) return false;
    out = v->text;
    return true;
}
inline std::string cardLabel(std::size_t i) { return "card " + std::to_string(i + 1); }
} // namespace detail

// The /chat/cards text as cards (see the header). Never throws on bad input.
inline Parsed parseCards(std::string_view json)
{
    Parsed p;
    auto const whole = [&p](std::string why) {
        p.ok = false;
        p.cards.clear();
        p.problems.assign(1, "toy box: " + why + "; the cards are not changed");
        return p;
    };
    if (json.size() > kMaxBytes) return whole("more than 8 KB");
    if (!rackjson::isValidUtf8(json)) return whole("not valid UTF-8");
    rackjson::Value root;
    std::string error;
    if (!rackjson::Parser(json).parse(root, error)) return whole("not valid JSON (" + error + ")");
    if (root.kind != rackjson::Value::Kind::Object) return whole("not an object { \"version\": 1, \"cards\": [...] }");
    auto const* version = root.find("version");
    if (!version || version->kind != rackjson::Value::Kind::Number || version->text != "1") return whole("\"version\" must be 1");
    auto const* list = root.find("cards");
    if (!list || list->kind != rackjson::Value::Kind::Array) return whole("\"cards\" must be a list");
    p.ok = true;
    std::size_t const considered = std::min(list->items.size(), kMaxCards);
    for (std::size_t i = 0; i < considered; ++i) {
        auto const& item = list->items[i];
        Card c;
        std::string why;
        if (item.kind != rackjson::Value::Kind::Object) why = "not an object";
        else if (!detail::text(item, "name", c.name) || !nameOk(c.name)) why = "\"name\" is no slug of at most 32 characters";
        else if (!detail::text(item, "title", c.title) || !printableOk(c.title, kTitleMax)) why = "\"title\" is not 1..32 printable characters";
        else if (!detail::text(item, "line", c.line) || !printableOk(c.line, kLineMax)) why = "\"line\" is not 1..120 printable characters";
        else if (!detail::text(item, "sigil", c.sigil) || !sigilOk(c.sigil)) why = "\"sigil\" is no slug of at most 16 characters";
        else {
            for (auto const& have : p.cards)
                if (have.name == c.name) why = "the name is used twice";
        }
        if (!why.empty()) {
            p.problems.push_back("toy box: " + detail::cardLabel(i) + ": " + why + ", skipped");
            continue;
        }
        p.cards.push_back(std::move(c));
    }
    if (list->items.size() > kMaxCards) p.problems.push_back("toy box: more than 12 cards, the rest are skipped");
    return p;
}

// ---- the row ------------------------------------------------------------------------------------------------------------------

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    bool contains(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

inline constexpr float kSidePad = 12.0f;
inline constexpr float kGap = 5.0f;
inline constexpr float kCardMaxW = 58.0f;
inline constexpr float kCardMinW = 14.0f;
inline constexpr float kAspect = 1.38f; // height / width: a playing card

// ONE row of `count` cards across `width` (picture v57: the seven sit side by side, never two rows): as wide as fits, at most kCardMaxW,
// never less than kCardMinW (a sidebar narrower than that cuts the last ones off: they are still in the list). y = top.
inline std::vector<Rect> rowLayout(float width, std::size_t count, float top)
{
    std::vector<Rect> out;
    if (count == 0 || !std::isfinite(width) || !std::isfinite(top)) return out;
    float const n = static_cast<float>(count);
    float const room = std::max(0.0f, width - 2.0f * kSidePad - (n - 1.0f) * kGap);
    float const w = std::floor(std::clamp(room / n, kCardMinW, kCardMaxW));
    float const h = std::floor(w * kAspect);
    out.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
        out.push_back({ kSidePad + static_cast<float>(i) * (w + kGap), top, w, h });
    return out;
}

// the card under a point, or -1
inline int cardAt(std::vector<Rect> const& row, float x, float y)
{
    for (std::size_t i = 0; i < row.size(); ++i)
        if (row[i].contains(x, y)) return static_cast<int>(i);
    return -1;
}

// The small number in a card's corner (v47: 0, I, II, ... V; the box numbers by place, the last one too).
inline std::string numeral(std::size_t index)
{
    static char const* const romans[] = { "0", "I", "II", "III", "IV", "V", "VI", "VII", "VIII", "IX", "X", "XI" };
    return index < sizeof(romans) / sizeof(romans[0]) ? romans[index] : std::to_string(index);
}

// ---- playing a card -------------------------------------------------------------------------------------------------------------

// The thing a card is on the drag: source kSource, kind `spell`, id = the name (a word). False: the name breaks the drag's rules.
inline bool spellStart(Card const& c, drag::Start& out)
{
    out = drag::Start {};
    if (!nameOk(c.name) || !drag::wordOk(c.name.c_str(), drag::kIdChars)) return false;
    out.source = kSource;
    std::memcpy(out.kind, kKind, std::strlen(kKind) + 1);
    out.id.isFloat = false;
    std::memcpy(out.id.sym, c.name.c_str(), c.name.size() + 1);
    return true;
}

// The pill's chips for a card: `[{"kind":"spell","name":"<name>"}]` ("" for a name that is no slug: nothing is sent then). A slug needs no
// escaping in JSON.
inline std::string spellChipsJson(std::string_view name)
{
    if (!nameOk(name)) return {};
    return std::string("[{\"kind\":\"spell\",\"name\":\"") + std::string(name) + "\"}]";
}

// What the pill sends as the words when she typed none (the card alone is the ask).
inline std::string promptFor(std::string_view typed, std::string_view name)
{
    if (!typed.empty()) return std::string(typed);
    return std::string(kNoWordsPrompt) + std::string(name);
}

// Where a card let go on a canvas lands (the drop, in this order):
enum class DropOn {
    Widget,    // an ai.* widget: the thing drag delivers it
    Selection, // a box of the selection, or inside the selection's frame: the pill opens on the selection
    Box,       // a box that is not selected: it becomes the selection, the pill opens on it
    Nothing    // the glass, outside any canvas: nothing happens, the card stays in the box
};
inline DropOn dropOn(bool overAiWidget, bool overBox, bool boxSelected, bool insideSelectionFrame)
{
    if (overAiWidget) return DropOn::Widget;
    if (overBox) return boxSelected ? DropOn::Selection : DropOn::Box;
    if (insideSelectionFrame) return DropOn::Selection;
    return DropOn::Nothing;
}

} // namespace mcp::toybox
