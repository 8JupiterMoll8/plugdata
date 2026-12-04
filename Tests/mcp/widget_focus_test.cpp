// The chip -> selection pill plumbing, the parts that need neither Pd nor JUCE (Source/Mcp/McpWidgetFocus.h).
// The artist's decision (2026-11-18): there is ONE way to talk to the AI about something on the canvas: select it, the
// selection pill opens, type, Enter. A widget's chip ("AI...") is a shortcut for that:
//  - typed text + Enter = a normal pill message (with the widget in the selection);
//  - Enter on NOTHING with exactly one ai.* widget selected = "complete it" (the widget asks, as its chip did before);
//  - Escape = close, nothing sent.
// pillEnterAction is that table; widgetOfBoxName tells which box is an askable widget (a class, its pd-lua shadow class, the
// legacy dashed class or the wrapper abstraction's file), so a widget the artist selected by hand completes the same way.
// Build + run: scripts/test-bridge-safety.sh
#include "../../Source/Mcp/McpWidgetFocus.h"

#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>

static int failures = 0;
#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
            ++failures;                                                        \
        }                                                                      \
    } while (0)

using mcp::PillOutcome;
using mcp::PillKey;

namespace {

void enterAndEscape()
{
    // typed text + Enter: a normal pill message, whatever the selection holds (a widget or not, one box or many)
    CHECK(mcp::pillAction(PillKey::Enter, false, 1, true) == PillOutcome::SendPrompt);
    CHECK(mcp::pillAction(PillKey::Enter, false, 1, false) == PillOutcome::SendPrompt);
    CHECK(mcp::pillAction(PillKey::Enter, false, 3, false) == PillOutcome::SendPrompt);
    // Enter on nothing: complete the widget, only when the selection is exactly one widget
    CHECK(mcp::pillAction(PillKey::Enter, true, 1, true) == PillOutcome::CompleteWidget);
    CHECK(mcp::pillAction(PillKey::Enter, true, 1, false) == PillOutcome::Dismiss); // one box, not a widget: nothing to send
    CHECK(mcp::pillAction(PillKey::Enter, true, 2, true) == PillOutcome::Dismiss);  // two boxes: no single widget to complete
    CHECK(mcp::pillAction(PillKey::Enter, true, 0, false) == PillOutcome::Dismiss);
    // Escape: close and send nothing, whatever was typed or selected
    for (bool empty : { true, false })
        for (int n : { 0, 1, 2 })
            for (bool w : { true, false })
                CHECK(mcp::pillAction(PillKey::Escape, empty, n, w) == PillOutcome::Dismiss);
}

void boxNames()
{
    // the dotted class, its pd-lua shadow class, the legacy dashed class, the wrapper abstraction's file
    CHECK(mcp::widgetOfBoxName("ai.tap") == "ai.tap");
    CHECK(mcp::widgetOfBoxName("ai.tap:gfx") == "ai.tap");
    CHECK(mcp::widgetOfBoxName("ai-tap") == "ai.tap");
    CHECK(mcp::widgetOfBoxName("ai-draw:gfx") == "ai.draw");
    CHECK(mcp::widgetOfBoxName("ai.dice.pd") == "ai.dice");
    CHECK(mcp::widgetOfBoxName("ai.knob.pd") == "ai.knob");
    for (char const* w : { "sketch", "knob", "dice", "grid", "paint", "strip", "listen", "tap", "draw" }) {
        CHECK(mcp::widgetOfBoxName((std::string("ai.") + w).c_str()) == std::string("ai.") + w);
        CHECK(mcp::widgetOfBoxName((std::string("ai-") + w + ":gfx").c_str()) == std::string("ai.") + w);
    }
    // not askable widgets: other boxes, the widgets without an ask chip, the loopers (their word names an instance), junk
    CHECK(mcp::widgetOfBoxName("osc~").empty());
    CHECK(mcp::widgetOfBoxName("pd").empty());
    CHECK(mcp::widgetOfBoxName("ai.image").empty());
    CHECK(mcp::widgetOfBoxName("ai-cam").empty());
    CHECK(mcp::widgetOfBoxName("ai-loop2").empty());
    CHECK(mcp::widgetOfBoxName("ai.loop~.pd").empty());
    CHECK(mcp::widgetOfBoxName("ai.loop_0").empty());
    CHECK(mcp::widgetOfBoxName("ai.tap.pd.pd").empty());
    CHECK(mcp::widgetOfBoxName("ai.tap:gfx:gfx").empty());
    CHECK(mcp::widgetOfBoxName("").empty());
    CHECK(mcp::widgetOfBoxName(nullptr).empty());
    CHECK(mcp::widgetOfBoxName("ai.").empty());
    CHECK(mcp::widgetOfBoxName("AI.tap").empty());
}

void luaChildNames()
{
    // inside a wrapper abstraction (ai.dice.pd holds [ai-dice]) the pd-lua object is the box named for the widget
    CHECK(mcp::isWidgetObjectName("ai-dice", "ai.dice"));
    CHECK(mcp::isWidgetObjectName("ai-dice:gfx", "ai.dice"));
    CHECK(mcp::isWidgetObjectName("ai.dice", "ai.dice"));
    CHECK(mcp::isWidgetObjectName("ai.dice:gfx", "ai.dice"));
    CHECK(!mcp::isWidgetObjectName("ai-knob", "ai.dice"));
    CHECK(!mcp::isWidgetObjectName("r", "ai.dice"));
    CHECK(!mcp::isWidgetObjectName("ai-dice.pd", "ai.dice"));
    CHECK(!mcp::isWidgetObjectName(nullptr, "ai.dice"));
}

// widgetTellMessage: the one word the pill's plumbing tells a widget (`focused <ptr>` when the pill opened on it, `ask <ptr>` for Enter on no text)
// and where it goes. An ai.* widget hears `<word> <hex>` as a list on its own ai-<word>-in. A nature.* widget (nature.ball) has no ai-<word>-in:
// its door is the family's shared `nature-in`, which takes `to <address> <word> <atoms...>`, so it hears `to p<hex> <word> <hex>` (address = this box,
// the atom after the word = the box's id the widget compares with its own). Only focused and ask go through that door; the door's words that are
// the artist's alone (sound, speaker, sel) can never leave from here.
void tellMessages()
{
    mcp::WidgetTell t;
    CHECK(mcp::widgetTellMessage("ai.tap", "focused", 0x55d0c8a3b2a0ULL, t));
    CHECK(t.inName == "ai-tap-in");
    CHECK((t.atoms == std::vector<std::string> { "focused", "55d0c8a3b2a0" }));
    CHECK(mcp::widgetTellMessage("ai.midi5", "ask", 0x1f, t));
    CHECK(t.inName == "ai-midi5-in");
    CHECK((t.atoms == std::vector<std::string> { "ask", "1f" }));

    CHECK(mcp::widgetTellMessage("nature.ball", "focused", 0x55d0c8a3b2a0ULL, t));
    CHECK(t.inName == "nature-in");
    CHECK((t.atoms == std::vector<std::string> { "to", "p55d0c8a3b2a0", "focused", "55d0c8a3b2a0" }));
    CHECK(mcp::widgetTellMessage("nature.ball", "ask", 0x1f, t));
    CHECK(t.inName == "nature-in");
    CHECK((t.atoms == std::vector<std::string> { "to", "p1f", "ask", "1f" }));
    CHECK(mcp::widgetTellMessage("nature.flock", "ask", 0xabcdef0123456789ULL, t));
    CHECK((t.atoms == std::vector<std::string> { "to", "pabcdef0123456789", "ask", "abcdef0123456789" })); // 16 hex digits fit

    // refusals leave the out untouched
    mcp::WidgetTell keep;
    keep.inName = "kept";
    keep.atoms = { "kept" };
    auto const untouched = [&keep] { return keep.inName == "kept" && keep.atoms.size() == 1 && keep.atoms[0] == "kept"; };
    CHECK(!mcp::widgetTellMessage("ai.tap", "ask", 0, keep) && untouched());              // no pointer, no object
    CHECK(!mcp::widgetTellMessage("nature.ball", "ask", 0, keep) && untouched());
    CHECK(!mcp::widgetTellMessage("pd", "ask", 0x10, keep) && untouched());               // not a widget
    CHECK(!mcp::widgetTellMessage("", "ask", 0x10, keep) && untouched());
    CHECK(!mcp::widgetTellMessage(nullptr, "ask", 0x10, keep) && untouched());
    CHECK(!mcp::widgetTellMessage("nature.Ball", "ask", 0x10, keep) && untouched());
    CHECK(!mcp::widgetTellMessage("nature.", "ask", 0x10, keep) && untouched());
    CHECK(!mcp::widgetTellMessage("nature.ball:gfx", "ask", 0x10, keep) && untouched());
    CHECK(!mcp::widgetTellMessage("ai.Tap", "ask", 0x10, keep) && untouched());
    CHECK(!mcp::widgetTellMessage("ai.tap", nullptr, 0x10, keep) && untouched());         // no word
    CHECK(!mcp::widgetTellMessage("ai.tap", "", 0x10, keep) && untouched());
    CHECK(!mcp::widgetTellMessage("nature.ball", nullptr, 0x10, keep) && untouched());
    // the nature door takes the fork's two words only: never sound, speaker or sel (hers alone), nor anything else
    for (char const* word : { "sound", "speaker", "sel", "who", "reload", "Ask", "ask ", "focused2", "to", "" })
        CHECK(!mcp::widgetTellMessage("nature.ball", word, 0x10, keep) && untouched());
    // the nature branch does not bend the ai.* names: the derived ai-<word>-in stays ai.* only
    char buf[64] = {};
    CHECK(!mcp::widgetAskInName("nature.ball", buf, sizeof(buf)));
}

void natureBoxesAreNotAskableBoxes()
{
    // A hand-selected [nature.ball] is NOT a widget the pill completes (widgetOfBoxName / widgetPillAskable stay ai.* only): the server has no reader that
    // pairs a selected nature.ball box with its address yet, and a box counted as an askable widget silences the canvas robot's bubble, so a typed
    // line about the ball would have no answer anywhere. The chip path (the focus word carries the target) does not need it.
    CHECK(mcp::widgetOfBoxName("nature.ball").empty());
    CHECK(mcp::widgetOfBoxName("nature.ball:gfx").empty());
    CHECK(mcp::widgetOfBoxName("nature.ball.pd").empty());
    CHECK(!mcp::widgetPillAskable("nature.ball"));
}

void targetCarriesTheDock()
{
    // the pill's target holds what the chip's focus word asked for; it never changes who the target is
    mcp::WidgetPillTarget t;
    CHECK(!t.valid() && !t.dock.docked && !t.dock.hasSubject());
    t.widget = "ai.midi5";
    t.luaPtr = 0x55d0;
    CHECK(t.valid() && !t.dock.docked);
    t.dock.docked = true;
    t.dock.w = 432;
    CHECK(t.valid() && t.dock.docked && t.dock.w == 432);
}

} // namespace

int main()
{
    enterAndEscape();
    boxNames();
    luaChildNames();
    tellMessages();
    natureBoxesAreNotAskableBoxes();
    targetCarriesTheDock();
    if (failures) {
        std::printf("widget_focus_test: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("widget_focus_test: ok\n");
    return 0;
}
