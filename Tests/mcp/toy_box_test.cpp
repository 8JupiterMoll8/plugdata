// The toy box (plan faces-like-midi5 M1), the parts that need neither Pd nor JUCE (Source/Mcp/McpToyBox.h):
//  - /chat/cards: what parses, what a card needs, what is skipped (never half a card), what refuses the whole text;
//  - the row: one row, as wide as fits, clamped; the card under a point; the corner numerals;
//  - playing a card: the thing it is on the drag (and the exact `drop` / `dragged` words the widgets hear), the pill's chips JSON, the
//    words with none typed, where a drop lands.
// Build + run: scripts/test-bridge-safety.sh
#include "../../Source/Mcp/McpToyBox.h"

#include <cstdio>
#include <cstring>
#include <string>

static int failures = 0;
#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
            ++failures;                                                        \
        }                                                                      \
    } while (0)

using namespace mcp::toybox;

namespace {

// the server's payload for the hand of seven (services/toy-box-push.ts toyBoxPayload, data/cards.json)
char const* const kSeven = R"({"version":1,"cards":[
 {"name":"chance","title":"chance","line":"a small surprise beside your selection, one knob","sigil":"dice"},
 {"name":"space","title":"space","line":"a room or a delay after your sound: wet and tail","sigil":"rings"},
 {"name":"kick","title":"kick","line":"one kick voice with a pattern, one hit measured","sigil":"kick"},
 {"name":"tidy","title":"tidy","line":"moves the selected boxes into order, nothing else","sigil":"bars"},
 {"name":"arrange","title":"arrange","line":"an order and lengths for your scenes, yours to keep","sigil":"blocks"},
 {"name":"gem","title":"gem","line":"a picture driven by the sound, beside it","sigil":"eye"},
 {"name":"own","title":"your own","line":"your own recipe: Alphi follows your words","sigil":"plus"}]})";

std::string card(std::string const& name, std::string const& title = "t", std::string const& line = "a line", std::string const& sigil = "dice")
{
    return "{\"name\":\"" + name + "\",\"title\":\"" + title + "\",\"line\":\"" + line + "\",\"sigil\":\"" + sigil + "\"}";
}

std::string cards(std::string const& inner) { return "{\"version\":1,\"cards\":[" + inner + "]}"; }

void testParse()
{
    std::printf("the server's cards\n");
    auto const p = parseCards(kSeven);
    CHECK(p.ok);
    CHECK(p.problems.empty());
    CHECK(p.cards.size() == 7);
    CHECK(p.cards[1].name == "space" && p.cards[1].title == "space" && p.cards[1].sigil == "rings");
    CHECK(p.cards[6].title == "your own");
    CHECK(p.cards[0].line == "a small surprise beside your selection, one knob");

    // the whole text refused: the bridge keeps what it had
    for (char const* bad : { "", "[]", "{\"cards\":[]}", "{\"version\":2,\"cards\":[]}", "{\"version\":\"1\",\"cards\":[]}", "{\"version\":1}",
             "{\"version\":1,\"cards\":{}}", "{not json", "{\"version\":1,\"cards\":[]} x" }) {
        auto const r = parseCards(bad);
        CHECK(!r.ok);
        CHECK(r.cards.empty());
        CHECK(r.problems.size() == 1);
    }
    CHECK(!parseCards(std::string(kMaxBytes + 1, ' ')).ok);
    CHECK(!parseCards("{\"version\":1,\"cards\":[\xff]}").ok);

    // an empty list is a good text with no cards
    auto const empty = parseCards(cards(""));
    CHECK(empty.ok && empty.cards.empty() && empty.problems.empty());

    // a bad card is skipped, one line each; the good ones stay, in order
    auto const mixed = parseCards(cards(card("space") + "," + card("Space") + "," + card("x\\\"y") + "," + card("tidy", "") + "," + card("gem", "g", "") + ","
        + card("kick", "k", "two\\nlines") + "," + card("arrange", "a", "l", "Blocks!") + "," + card("space") + ",3," + card("own")));
    CHECK(mixed.ok);
    CHECK(mixed.cards.size() == 2);
    CHECK(mixed.cards[0].name == "space" && mixed.cards[1].name == "own");
    CHECK(mixed.problems.size() == 8);
    CHECK(mixed.problems[6].find("twice") != std::string::npos);
    CHECK(mixed.problems[7].find("not an object") != std::string::npos);

    // the limits
    CHECK(parseCards(cards(card(std::string(32, 'a')))).cards.size() == 1);
    CHECK(parseCards(cards(card(std::string(33, 'a')))).cards.empty());
    CHECK(parseCards(cards(card("a", std::string(32, 'T')))).cards.size() == 1);
    CHECK(parseCards(cards(card("a", std::string(33, 'T')))).cards.empty());
    CHECK(parseCards(cards(card("a", "t", std::string(120, 'l')))).cards.size() == 1);
    CHECK(parseCards(cards(card("a", "t", std::string(121, 'l')))).cards.empty());
    CHECK(parseCards(cards(card("a", "t", "l", std::string(17, 's')))).cards.empty());
    std::string many;
    for (int i = 0; i < 14; ++i) many += (i ? "," : "") + card("c" + std::to_string(i));
    auto const lots = parseCards(cards(many));
    CHECK(lots.ok && lots.cards.size() == kMaxCards);
    CHECK(!lots.problems.empty() && lots.problems.back().find("more than 12") != std::string::npos);
    // a missing field
    CHECK(parseCards(cards("{\"name\":\"a\",\"title\":\"t\",\"line\":\"l\"}")).cards.empty());
    // unicode in the title (outside printable ASCII) is refused, never half drawn
    CHECK(parseCards(cards(card("a", "caf\xc3\xa9"))).cards.empty());

    Card a { "a", "t", "l", "s" };
    Card b = a;
    CHECK(a == b);
    b.line = "m";
    CHECK(a != b);
}

void testRow()
{
    std::printf("the row\n");
    auto const r = rowLayout(300.0f, 7, 30.0f);
    CHECK(r.size() == 7);
    CHECK(r[0].x == kSidePad && r[0].y == 30.0f);
    // (300 - 24 - 30) / 7 = 35.1 -> 35 wide, 48 high
    CHECK(r[0].w == 35.0f && r[0].h == 48.0f);
    CHECK(r[6].x + r[6].w <= 300.0f - kSidePad + 0.5f);
    for (std::size_t i = 1; i < r.size(); ++i) CHECK(r[i].x == r[i - 1].x + r[i - 1].w + kGap);
    // wide: at most kCardMaxW; narrow: never under kCardMinW (one row always)
    CHECK(rowLayout(2000.0f, 7, 0.0f)[0].w == kCardMaxW);
    CHECK(rowLayout(60.0f, 7, 0.0f)[0].w == kCardMinW);
    CHECK(rowLayout(300.0f, 0, 0.0f).empty());
    CHECK(rowLayout(-5.0f, 3, 0.0f)[0].w == kCardMinW);

    CHECK(cardAt(r, r[2].x + 1.0f, 31.0f) == 2);
    CHECK(cardAt(r, r[2].x + r[2].w + 1.0f, 31.0f) == -1); // the gap
    CHECK(cardAt(r, r[0].x + 1.0f, 29.0f) == -1);
    CHECK(cardAt(r, r[6].x + r[6].w - 0.5f, 30.0f + r[6].h - 0.5f) == 6);

    CHECK(numeral(0) == "0" && numeral(1) == "I" && numeral(4) == "IV" && numeral(6) == "VI" && numeral(11) == "XI" && numeral(12) == "12");
}

void testPlay()
{
    std::printf("playing a card\n");
    Card space { "space", "space", "a room", "rings" };
    mcp::drag::Start s;
    CHECK(spellStart(space, s));
    CHECK(s.source == kSource);
    CHECK(std::strcmp(s.kind, "spell") == 0);
    CHECK(!s.id.isFloat && std::strcmp(s.id.sym, "space") == 0);
    CHECK(s.payloadCount == 0);
    CHECK(!spellStart(Card { "Not A Slug", "x", "y", "z" }, s));
    CHECK(!spellStart(Card { "", "x", "y", "z" }, s));

    // the words a widget hears, exactly (THING-DRAG.md 2.2)
    spellStart(space, s);
    mcp::drag::OutAtom w[mcp::drag::kMaxOutAtoms];
    int const n = mcp::drag::dropWords(s, 0x5f0895f544a0ull, 120.4, 30.6, w, mcp::drag::kMaxOutAtoms);
    CHECK(n == 7);
    CHECK(std::strcmp(w[0].sym, "drop") == 0 && std::strcmp(w[1].sym, "5f0895f544a0") == 0 && std::strcmp(w[2].sym, "spell") == 0);
    CHECK(std::strcmp(w[3].sym, "space") == 0 && w[4].isFloat && w[4].num == 120.0 && w[5].num == 31.0);
    CHECK(std::strcmp(w[6].sym, "70b0c5") == 0);
    int const m = mcp::drag::draggedWords(s, 0, w, mcp::drag::kMaxOutAtoms);
    CHECK(m == 5 && std::strcmp(w[1].sym, "70b0c5") == 0 && std::strcmp(w[4].sym, "none") == 0);
    char label[64];
    mcp::drag::ghostLabel(s, label, sizeof(label));
    CHECK(std::strcmp(label, "spell space") == 0);

    // the pill's chips and words
    CHECK(spellChipsJson("space") == "[{\"kind\":\"spell\",\"name\":\"space\"}]");
    CHECK(spellChipsJson("Space").empty());
    CHECK(spellChipsJson("a\"b").empty());
    CHECK(spellChipsJson("").empty());
    CHECK(promptFor("wetter please", "space") == "wetter please");
    CHECK(promptFor("", "space") == "play the card space");

    // where a drop lands
    CHECK(dropOn(true, true, true, true) == DropOn::Widget);
    CHECK(dropOn(false, true, true, false) == DropOn::Selection);
    CHECK(dropOn(false, true, false, true) == DropOn::Box);
    CHECK(dropOn(false, false, false, true) == DropOn::Selection);
    CHECK(dropOn(false, false, false, false) == DropOn::Nothing);
}

} // namespace

int main()
{
    testParse();
    testRow();
    testPlay();
    if (failures) {
        std::printf("toy_box_test: %d FAILED\n", failures);
        return 1;
    }
    std::printf("toy_box_test: OK\n");
    return 0;
}
