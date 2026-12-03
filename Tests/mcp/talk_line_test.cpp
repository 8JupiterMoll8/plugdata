// Unit tests for the talk line and the after-answer view (Source/Mcp/McpTalkLine.h), JUCE-free:
//  - the engine's record: new boxes, changes (a retype moves the mark to the new box, keeps the first `before`), bounded, per canvas
//    and per time window, a delete forgets;
//  - the bubble's rows: a tick ONLY when the server's word proves it (`changed` ticks the change rows; `measured` above -60 dB ticks
//    audible; a silence and a missing word never tick), the rows are bounded with "+ n more";
//  - the talk line's layout and the subject chip label; the after-answer geometry and the tab's keys.
// Build + run: scripts/test-bridge-safety.sh
#include "../../Source/Mcp/McpTalkLine.h"

#include <cstdio>
#include <string>

static int failures = 0;
#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
            ++failures;                                                        \
        }                                                                      \
    } while (0)

using namespace mcp;

namespace {

int cA = 1, cB = 2, b1 = 11, b2 = 12, b3 = 13;

void marksRecordWhatTheEngineDid()
{
    AnswerMarks m;
    m.noteNew(&cA, &b1, "freeverb~", 100);
    m.noteChanged(&cA, &b2, &b2, "lop~ 2400", "lop~ 900", 110);
    m.noteChanged(&cA, &b3, &b3, "same", "same", 120); // no visible change: nothing
    auto all = m.since(&cA, 0);
    CHECK(all.size() == 2);
    CHECK(all[0].kind == AnswerMarkKind::New && all[0].after == "freeverb~");
    CHECK(all[1].kind == AnswerMarkKind::Changed && all[1].before == "lop~ 2400" && all[1].after == "lop~ 900");
    CHECK(m.since(&cB, 0).empty());     // another canvas
    CHECK(m.since(&cA, 105).size() == 1); // the time window
    // a retype recreates the box: the mark follows it and keeps the first `before`
    int b2b = 22;
    m.noteChanged(&cA, &b2, &b2b, "lop~ 900", "lop~ 700", 130);
    all = m.since(&cA, 0);
    CHECK(all.size() == 2 && all[1].box == &b2b && all[1].before == "lop~ 2400" && all[1].after == "lop~ 700");
    // a box the AI made and then retyped stays new
    int b1b = 21;
    m.noteChanged(&cA, &b1, &b1b, "freeverb~", "freeverb~ 0.8", 140);
    all = m.since(&cA, 0);
    CHECK(all[0].kind == AnswerMarkKind::New && all[0].box == &b1b && all[0].after == "freeverb~ 0.8");
    m.forgetBox(&b1b);
    CHECK(m.since(&cA, 0).size() == 1);
    // a new answer on canvas A: A's marks go, B's stay; a box made before it and changed after it is "changed"
    int b4 = 14;
    m.noteNew(&cB, &b4, "osc~", 150);
    m.noteNew(&cA, &b3, "lop~ 2400", 150);
    m.startAnswer(&cA);
    CHECK(m.since(&cA, 0).empty() && m.since(&cB, 0).size() == 1);
    m.noteChanged(&cA, &b3, &b3, "lop~ 2400", "lop~ 900", 160);
    all = m.since(&cA, 0);
    CHECK(all.size() == 1 && all[0].kind == AnswerMarkKind::Changed && all[0].before == "lop~ 2400");
    // null pointers are ignored
    m.noteNew(nullptr, &b1, "x", 1);
    m.noteNew(&cA, nullptr, "x", 1);
    CHECK(m.size() == 2); // A: the lop~ change, B: osc~
}

void changedBackAndReusedAddresses()
{
    AnswerMarks m;
    m.noteChanged(&cA, &b1, &b1, "lop~ 2400", "lop~ 900", 1);
    m.noteChanged(&cA, &b1, &b1, "lop~ 900", "lop~ 2400", 2); // back to where it was: no mark
    CHECK(m.since(&cA, 0).empty());
    m.noteNew(&cA, &b2, "osc~", 3);
    m.noteChanged(&cA, &b3, &b2, "lop~ 1", "lop~ 2", 4); // the retype reused b2's address: one mark on b2
    auto all = m.since(&cA, 0);
    CHECK(all.size() == 1 && all[0].kind == AnswerMarkKind::Changed && all[0].after == "lop~ 2");
}

void liveViewAndNarrowLines()
{
    CHECK(afterAnswerLive(true, 0, 1000, true));
    CHECK(!afterAnswerLive(true, 0, 1000, false));            // not drawn: nothing clickable
    CHECK(!afterAnswerLive(false, 0, 1000, true));
    CHECK(!afterAnswerLive(true, 0, kAnswerWaitMs + 1, true)); // too old
    auto n = talkLineLayout(200.0f, 30.0f, 40.0f);
    CHECK(n.hasEnter && !n.hasLane && n.textRight <= n.enterX);
    auto t = talkLineLayout(100.0f, 30.0f, 40.0f);
    CHECK(!t.hasEnter && !t.hasLane && t.textRight <= 100.0f && t.laneX >= 0.0f);
    auto longChip = talkLineLayout(300.0f, 400.0f, 40.0f);
    CHECK(longChip.chipW <= 135.0f);
    CHECK(longChip.spellW == 0.0f);
    // the toy box's spell chip: right after the subject chip, the words after it, at most a third of the line
    auto spell = talkLineLayout(460.0f, 40.0f, 40.0f, 35.0f);
    CHECK(spell.spellX == spell.chipX + spell.chipW + kTalkGap);
    CHECK(spell.spellW > 35.0f && spell.spellW <= 460.0f / 3.0f);
    CHECK(spell.textX == spell.spellX + spell.spellW + kTalkGap);
    CHECK(spell.textRight > spell.textX);
    auto spellNoSubject = talkLineLayout(460.0f, 0.0f, 40.0f, 35.0f);
    CHECK(spellNoSubject.spellX == kTalkChipX);
    auto spellLong = talkLineLayout(300.0f, 0.0f, 40.0f, 900.0f);
    CHECK(spellLong.spellW <= 100.0f);
    // a long subject and a spell on a narrow line: the words keep their 24 px, the chip gives way (review M2)
    for (float const w : { 200.0f, 300.0f }) {
        auto squeezed = talkLineLayout(w, 150.0f, 40.0f, 60.0f);
        CHECK(squeezed.spellW > 0.0f);
        CHECK(squeezed.textRight >= squeezed.textX);
        CHECK(squeezed.textX + 24.0f <= (squeezed.hasEnter ? squeezed.enterX : w) + 0.01f || squeezed.spellW <= kTalkChipPadX * 2.0f + kTalkSpellMark + 4.0f + kTalkSpellXW + 0.01f);
    }
    CHECK(answerNowMs() > 0);
}

void marksAreBoundedAndCleaned()
{
    AnswerMarks m;
    static int boxes[200];
    for (int i = 0; i < 200; ++i) m.noteNew(&cA, &boxes[i], "osc~", i);
    CHECK(m.size() == kAnswerMarksMax);
    CHECK(m.since(&cA, 0).front().box == &boxes[200 - kAnswerMarksMax]);
    AnswerMarks n;
    n.noteNew(&cA, &b1, "a\nb\t\tc   d", 0);
    CHECK(n.since(&cA, 0)[0].after == "a b c d");
    std::string longText(200, 'x');
    n.noteNew(&cA, &b2, longText, 0);
    CHECK(n.since(&cA, 0)[1].after.size() == kAnswerMarkChars);
    // a cut never ends inside a UTF-8 sequence (60 bytes: 59 x + a 2-byte char would split)
    std::string utf(59, 'x');
    utf += "\xC3\xA9";
    n.noteNew(&cA, &b3, utf, 0);
    CHECK(n.since(&cA, 0)[2].after == std::string(59, 'x'));
}

void ticksOnlyFromTheServersWord()
{
    std::vector<AnswerMark> marks { { &cA, &b1, AnswerMarkKind::Changed, "lop~ 2400", "lop~ 900", 0 },
                                    { &cA, &b2, AnswerMarkKind::New, "", "roomsize 0.8", 0 } };
    // no word: said plainly, no tick anywhere
    auto rows = answerRows(marks, TalkWork {});
    CHECK(rows.size() == 2);
    CHECK(rows[0].text == "lop~ 2400 \xE2\x86\x92 900" && !rows[0].tick);
    CHECK(rows[1].text == "new: roomsize 0.8" && !rows[1].tick);
    // changed + an audible reading: both ticked
    auto w = parseTalkWork("changed=2 measured=-14.2");
    rows = answerRows(marks, w);
    CHECK(rows.size() == 3);
    CHECK(rows[0].tick && rows[1].tick);
    CHECK(rows[2].text == "measured: audible -14 dB" && rows[2].tick);
    // a silent reading: said, never ticked
    rows = answerRows({}, parseTalkWork("measured=-100.0"));
    CHECK(rows.size() == 1 && rows[0].text == "measured: silent" && !rows[0].tick);
    // changed with no engine rows (a set[] on a GUI, a connection): one counted row
    rows = answerRows({}, parseTalkWork("changed=3"));
    CHECK(rows.size() == 1 && rows[0].text == "changed 3 things" && rows[0].tick);
    rows = answerRows({}, parseTalkWork("changed"));
    CHECK(rows.size() == 1 && rows[0].text == "changed it" && rows[0].tick);
    // explained: tags only
    rows = answerRows({}, parseTalkWork("explained"));
    CHECK(rows.size() == 1 && rows[0].tick);
    // a malformed word proves nothing
    rows = answerRows(marks, parseTalkWork("changed=x measured=loud"));
    CHECK(!rows[0].tick && !rows[1].tick && rows.size() == 2);
    // the word proves only what came before it: a later change of the AI's is said without a tick
    {
        std::vector<AnswerMark> two { { &cA, &b1, AnswerMarkKind::Changed, "lop~ 2400", "lop~ 900", 100 },
                                      { &cA, &b2, AnswerMarkKind::New, "", "osc~", 300 } };
        auto r = answerRows(two, parseTalkWork("changed=1"), 200);
        CHECK(r.size() == 2 && r[0].tick && !r[1].tick);
    }
    // nothing at all: no rows (the bubble then shows his sentence)
    CHECK(answerRows({}, TalkWork {}).empty());
}

void rowsAreBounded()
{
    std::vector<AnswerMark> many;
    static int boxes[9];
    for (int i = 0; i < 9; ++i) many.push_back({ &cA, &boxes[i], AnswerMarkKind::New, "", "osc~ " + std::to_string(i), 0 });
    auto rows = answerRows(many, parseTalkWork("changed=9 measured=-20"));
    CHECK(rows.size() == kBubbleRowsMax);
    CHECK(rows[rows.size() - 2].text == "+ 6 more" && !rows[rows.size() - 2].tick);
    CHECK(rows.back().text == "measured: audible -20 dB");
}

void changeTextSaysSharedWordsOnce()
{
    CHECK(changeText("lop~ 2400", "lop~ 900") == "lop~ 2400 \xE2\x86\x92 900");
    CHECK(changeText("osc~ 220", "phasor~ 220") == "osc~ 220 \xE2\x86\x92 phasor~ 220");
    CHECK(changeText("a b", "a b") == "a b \xE2\x86\x92 b"); // never empty after the arrow
    CHECK(beforeTail("lop~ 2400", "lop~ 900") == "2400");
    CHECK(beforeTail("osc~ 220", "phasor~ 220") == "osc~ 220");
    CHECK(beforeTail("lop~ 2400", "lop~ 2500") == "2400"); // a shared start inside a word does not cut the word
    CHECK(beforeTail("same", "same") == "same");
}

void talkLineLayoutAndChip()
{
    auto l = talkLineLayout(460.0f, 50.0f, 40.0f);
    CHECK(l.chipW == 68.0f);
    CHECK(l.textX == kTalkChipX + 68.0f + kTalkGap);
    CHECK(l.enterX == 460.0f - kTalkRightPad - kTalkEnterW);
    CHECK(l.laneX == l.enterX - kTalkGap - 40.0f);
    CHECK(l.textRight <= l.laneX);
    auto n = talkLineLayout(460.0f, 0.0f, 40.0f);
    CHECK(n.chipW == 0.0f && n.textX == kTalkChipX);
    auto tiny = talkLineLayout(100.0f, 200.0f, 40.0f); // never a negative text column
    CHECK(tiny.textRight >= tiny.textX && tiny.textRight <= 100.0f - kTalkRightPad); // never negative, never past the edge

    CHECK(selectionChipLabel(0, "x").empty());
    CHECK(selectionChipLabel(3, "x") == "3 boxes:");
    CHECK(selectionChipLabel(1, "lop~ 900") == "lop~ 900:");
    CHECK(selectionChipLabel(1, "") == "this:");
    CHECK(selectionChipLabel(1, "a very long object text that goes on") == "a very long object t...:");
}

void afterAnswerGeometryAndKeys()
{
    auto g = afterAnswerGeometry({ 100, 100, 80, 120 }, 200.0f, 3);
    CHECK(g.head.x == 100 + 80 + kHeadGap);
    CHECK(g.head.y == 100 + (120 - kHeadH) * 0.5f);
    CHECK(g.bubble.y + g.bubble.h < g.head.y);     // above his head
    CHECK(g.tab.y > g.head.y + kHeadH);            // under his head
    CHECK(g.bubble.h == 3 * kBubbleRowH + 2 * kBubblePadY);
    float const cx = g.head.x + kHeadW * 0.5f;
    CHECK(g.tab.x + g.tab.w * 0.5f == cx);         // the tab is centred under the head
    CHECK(g.bubble.x == g.head.x - kBubbleHeadInset); // the bubble starts at the head and runs right (2026-12-03: it never reaches back over the selection)
    for (int i = 0; i < kTabKeys; ++i) {
        auto r = answerKeyRect(g.tab, i);
        CHECK(answerKeyAt(g.tab, r.x + 5, r.y + 5) == static_cast<AnswerKey>(i + 1));
    }
    CHECK(answerKeyAt(g.tab, g.tab.x + 1, g.tab.y + 1) == AnswerKey::None); // the plate's rim is no key
    CHECK(answerKeyAt(g.tab, g.tab.x - 5, g.tab.y + 10) == AnswerKey::None);
    CHECK(answerKeyPrompt(AnswerKey::No) != nullptr && answerKeyPrompt(AnswerKey::Another) != nullptr);
    CHECK(answerKeyPrompt(AnswerKey::Keep) == nullptr && answerKeyPrompt(AnswerKey::Words) == nullptr);
}

// One line (2026-12-03): an ai.* widget that draws its OWN talk line is the pill; the floating selection pill gives way to it on a plain
// selection, never for a widget's own request, a toy-box card or Play, and every other selection keeps the pill as before.
void widgetOwnLineIsThePill()
{
    // the widget's name, from the box's text (its first word): the legacy and shadow spellings read the same
    CHECK(aiWidgetNameOfBoxText("ai.midi5 m5 12 110 0 3 4") == "ai.midi5");
    CHECK(aiWidgetNameOfBoxText("ai-midi5") == "ai.midi5");
    CHECK(aiWidgetNameOfBoxText("ai.midi5:gfx 1 2") == "ai.midi5");
    CHECK(aiWidgetNameOfBoxText("  ai.tap") == "ai.tap");
    CHECK(aiWidgetNameOfBoxText("lop~ 900").empty());
    CHECK(aiWidgetNameOfBoxText("").empty());
    CHECK(aiWidgetNameOfBoxText("ai.").empty());
    CHECK(aiWidgetNameOfBoxText("ai.Bad").empty());
    CHECK(aiWidgetNameOfBoxText("aixyz 1").empty());

    // which widgets have their own line: the conversation kit and the talk block carriers; the others keep the pill
    for (char const* w : { "ai.midi5", "ai.draw", "ai.tap", "ai.knob", "ai.dice", "ai.seq", "ai.grid", "ai.paint", "ai.sketch", "ai.strip", "ai.listen" })
        CHECK(widgetHasOwnTalkLine(w));
    for (char const* w : { "ai.jobs", "ai.sense8", "ai.ear", "ai.midi", "ai.kitchen", "ai.loop_0", "ai.loop", "ai.cam", "ai.image", "ai.nothing", "", "lop~" })
        CHECK(!widgetHasOwnTalkLine(w));
    CHECK(boxHasOwnTalkLine("ai.midi5 m5 12 110 0"));
    CHECK(boxHasOwnTalkLine("ai-dice"));
    CHECK(!boxHasOwnTalkLine("ai.kitchen"));
    CHECK(!boxHasOwnTalkLine("osc~ 440"));

    // the decision: exactly one box that has its own line, and nothing that asked for the pill by itself
    CHECK(selectionPillGivesWayToWidgetLine(1, true, false, false, false));
    CHECK(!selectionPillGivesWayToWidgetLine(1, false, false, false, false)); // a Pd box: the pill as before
    CHECK(!selectionPillGivesWayToWidgetLine(2, true, false, false, false));  // a widget plus boxes (or several): the pill as before
    CHECK(!selectionPillGivesWayToWidgetLine(0, true, false, false, false));
    CHECK(!selectionPillGivesWayToWidgetLine(1, true, true, false, false));   // the widget asked for focus itself (its pencil / request)
    CHECK(!selectionPillGivesWayToWidgetLine(1, true, false, true, false));   // a toy-box card was dropped on it
    CHECK(!selectionPillGivesWayToWidgetLine(1, true, false, false, true));   // Play mode

    // a pill that does show for a widget names it: the subject chip is "ai.midi5:", never the creation arguments
    CHECK(selectionChipLabel(1, "ai.midi5 m5 12 110 0 3 4 5 6 7 8 9") == "ai.midi5:");
    CHECK(selectionChipLabel(1, "ai-dice 1 2") == "ai.dice:");
    CHECK(selectionChipLabel(1, "ai.tap:gfx") == "ai.tap:");
    CHECK(selectionChipLabel(1, "lop~ 900") == "lop~ 900:"); // a Pd box keeps its own text
    CHECK(selectionChipLabel(1, "aiff-read 1") == "aiff-read 1:");
    CHECK(selectionChipLabel(2, "ai.midi5 m5") == "2 boxes:");
}


// ---- 2026-12-03 readable after-answer (owner live: the head, bubble and keys lay ON TOP of two canvas tags) ----

// A pretend font: every code point is 7 px wide (a cut mid-word or a missed wrap shows up as a width, not as a pixel guess).
float fakeWidth(std::string const& s)
{
    float n = 0;
    for (unsigned char c : s)
        if ((c & 0xC0) != 0x80) n += 7.0f;
    return n;
}

bool anyIntersects(TalkRect a, std::vector<TalkRect> const& rs)
{
    for (auto const& r : rs)
        if (r.w > 0 && r.h > 0 && a.intersects(r)) return true;
    return false;
}

void firstWordsCutAtAWord()
{
    CHECK(firstWords("short answer") == "short answer");
    // under the limit: whole, one line, blanks collapsed
    CHECK(firstWords("  two\n lines\t here ") == "two lines here");
    // over it: cut at a word, never in the middle of one, with the ellipsis
    std::string const longText = "[moses] splits a stream in two: numbers below the split go out the left outlet, the rest go right";
    auto const f = firstWords(longText);
    CHECK(f.size() >= 10 && f.size() <= 60 + 3); // 60 code points, the ellipsis is 3 bytes
    CHECK(f.compare(f.size() - 3, 3, "\xE2\x80\xA6") == 0);
    auto const body = f.substr(0, f.size() - 3);
    CHECK(longText.compare(0, body.size(), body) == 0);        // a prefix of the answer
    CHECK(longText[body.size()] == ' ');                       // that ends where a word ends
    CHECK(body.back() != ' ' && body.back() != ',' && body.back() != ':');
    // one very long word: hard cut at the limit
    auto const g = firstWords(std::string(100, 'x'));
    CHECK(g == std::string(60, 'x') + "\xE2\x80\xA6");
    // a code point is never split
    std::string utf;
    for (int i = 0; i < 80; ++i) utf += "\xC3\xA9"; // 80 x e-acute
    auto const h = firstWords(utf);
    CHECK(h == [] { std::string o; for (int i = 0; i < 60; ++i) o += "\xC3\xA9"; return o + "\xE2\x80\xA6"; }());
    CHECK(firstWords("").empty());
    CHECK(firstWords("   ").empty());
    // the cut can be asked shorter
    CHECK(firstWords("one two three four", 9) == "one two\xE2\x80\xA6");
}

void wrapWordsKeepsWordsWhole()
{
    auto w = [](std::string_view t, float room, std::size_t maxLines) { return wrapWords(t, room, maxLines, fakeWidth); };
    // fits: one line
    auto one = w("hello world", 200.0f, 3);
    CHECK(one.size() == 1 && one[0] == "hello world");
    // wraps at blanks: no line wider than the room, no word cut, nothing lost
    auto many = w("splits a stream in two numbers below the split", 14 * 7.0f, 6);
    std::string joined;
    for (auto const& l : many) {
        CHECK(fakeWidth(l) <= 14 * 7.0f);
        joined += (joined.empty() ? "" : " ") + l;
    }
    CHECK(joined == "splits a stream in two numbers below the split");
    CHECK(many.size() >= 3);
    // a word wider than a line is split by code points (and nothing is lost)
    auto big = w(std::string(30, 'y'), 10 * 7.0f, 5);
    CHECK(big.size() == 3 && big[0] == std::string(10, 'y') && big[2] == std::string(10, 'y'));
    // invalid UTF-8 (only continuation bytes), wider than the room: it ends, nothing loops forever (review 2026-12-03)
    auto bad = w(std::string(40, '\x80'), 5 * 7.0f, 0);
    CHECK(!bad.empty() && bad.size() <= 40);
    auto badCut = w(std::string(40, '\x80') + " " + std::string(40, '\x80'), 5 * 7.0f, 1);
    CHECK(badCut.size() == 1);
    // too many lines: the last one ends in the ellipsis and still fits
    auto cut = w("aaa bbb ccc ddd eee fff ggg hhh", 8 * 7.0f, 2);
    CHECK(cut.size() == 2);
    CHECK(fakeWidth(cut.back()) <= 8 * 7.0f);
    CHECK(cut.back().size() >= 3 && cut.back().compare(cut.back().size() - 3, 3, "\xE2\x80\xA6") == 0);
    CHECK(w("", 100.0f, 3).empty());
    CHECK(w("   ", 100.0f, 3).empty());
}

void explainedRowSaysTheAnswersFirstWords()
{
    // an explanation: the row is the answer's first words, the honest tick kept; no change rows
    auto rows = answerRows({}, parseTalkWork("explained"), INT64_MAX, "[moses] splits a stream in two: numbers below the split go left, the rest right");
    CHECK(rows.size() == 1 && rows[0].tick);
    CHECK(rows[0].text != "explained on the canvas");
    CHECK(rows[0].text.rfind("[moses] splits a stream", 0) == 0);
    CHECK(rows[0].text.size() <= 60 + 3);
    // no sentence at hand: the old plain receipt
    rows = answerRows({}, parseTalkWork("explained"));
    CHECK(rows.size() == 1 && rows[0].text == "explained on the canvas" && rows[0].tick);
    // the sentence is for an explanation only: a change keeps its change rows
    std::vector<AnswerMark> marks { { &cA, &b1, AnswerMarkKind::Changed, "lop~ 2400", "lop~ 900", 0 } };
    rows = answerRows(marks, parseTalkWork("changed=1"), INT64_MAX, "I closed the filter a bit");
    CHECK(rows.size() == 1 && rows[0].text == "lop~ 2400 \xE2\x86\x92 900");
}

void keysOnlyWhereThereIsSomethingToKeep()
{
    // a pure explanation, nothing the engine changed: no keys (the tick says it)
    CHECK(!answerKeysShown(parseTalkWork("explained"), 0));
    CHECK(!answerKeysShown(parseTalkWork("explained measured=-14.0"), 0));
    // a change, an idea (a new box), or a turn nothing is known about: the keys stay
    CHECK(answerKeysShown(parseTalkWork("changed=2"), 2));
    CHECK(answerKeysShown(parseTalkWork("changed"), 0));
    CHECK(answerKeysShown(parseTalkWork("explained"), 1)); // the engine did change a box: that is something to keep
    CHECK(answerKeysShown(TalkWork {}, 0));
    CHECK(answerKeysShown(parseTalkWork("measured=-20"), 0));
    // no tab, no keys: a click at the origin hits nothing
    TalkRect const none {};
    CHECK(answerKeyAt(none, 5, 5) == AnswerKey::None);
    CHECK(answerKeyAt(none, 20, 10) == AnswerKey::None);
}

void geometryWithoutTabAndLeftwards()
{
    auto g = afterAnswerGeometry({ 100, 100, 80, 22 }, 240.0f, 2, false);
    CHECK(g.tab.w == 0 && g.tab.h == 0); // no tab when there are no keys
    CHECK(g.bubble.h == 2 * kBubbleRowH + 2 * kBubblePadY);
    // the bubble no longer straddles the head: it starts at the head and runs right, so it never reaches back over the selection
    CHECK(g.bubble.x >= g.head.x - 8.0f);
    CHECK(g.bubble.right() > g.head.right());
    auto l = afterAnswerGeometry({ 100, 100, 80, 22 }, 240.0f, 2, true, true);
    CHECK(l.bubble.right() <= l.head.right() + 8.0f); // leftwards: the bubble runs left of the head
    CHECK(l.bubble.x < l.head.x);
}

std::vector<TalkRect> boxesOf(std::vector<TalkRect> a, std::vector<TalkRect> const& b)
{
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

void placementAvoidsEveryOverlayAndBox()
{
    // the owner's picture: two boxes, an AI tag right of each; his view was drawn right over the tags
    TalkRect const colors { 100, 100, 90, 22 }, moses { 100, 160, 90, 22 };
    TalkRect const subject { 100, 100, 90, 82 };
    TalkRect const tagA { 204, 100, 170, 22 }, tagB { 204, 160, 160, 22 };
    std::vector<TalkRect> const overlays { tagA, tagB };
    std::vector<TalkRect> const boxes { colors, moses };
    for (bool tab : { true, false }) {
        auto g = placeAfterAnswer(subject, overlays, boxes, 280.0f, 2, tab);
        auto const fp = afterAnswerFootprint(g);
        CHECK(!anyIntersects(fp, overlays));
        CHECK(!anyIntersects(fp, boxes));
        CHECK(g.side == AnswerSide::Right);
        CHECK(g.head.x >= tagA.right() + 8.0f); // right of the whole subject + tags cluster
        CHECK((g.tab.w > 0.0f) == tab);
    }
    // the old geometry (head 36 px from the boxes) is what landed on the tags: prove the test can see it
    auto old = afterAnswerGeometry(subject, 280.0f, 2);
    CHECK(anyIntersects(afterAnswerFootprint(old), overlays));

    // right is taken by a box: below the cluster
    std::vector<TalkRect> const wall { { 400, 0, 300, 400 } };
    auto below = placeAfterAnswer(subject, overlays, boxesOf(boxes, wall), 280.0f, 2, true);
    CHECK(below.side == AnswerSide::Below);
    CHECK(!anyIntersects(afterAnswerFootprint(below), overlays));
    CHECK(!anyIntersects(afterAnswerFootprint(below), boxesOf(boxes, wall)));
    CHECK(afterAnswerFootprint(below).y >= 182.0f); // under the subject (and its tags)

    // right and below taken: left of the cluster
    TalkRect const farSubject { 500, 100, 90, 82 };
    std::vector<TalkRect> const hemmed { farSubject, { 640, 0, 300, 400 }, { 0, 215, 1200, 300 } };
    auto left = placeAfterAnswer(farSubject, {}, hemmed, 280.0f, 2, true);
    CHECK(left.side == AnswerSide::Left);
    CHECK(!anyIntersects(afterAnswerFootprint(left), hemmed));
    CHECK(afterAnswerFootprint(left).right() <= 500.0f);

    // a region wash around the subject is an overlay too: he stands beside it, not on it
    TalkRect const region { 80, 70, 360, 140 };
    auto reg = placeAfterAnswer(subject, { region, tagA, tagB }, boxes, 280.0f, 2, true);
    CHECK(!anyIntersects(afterAnswerFootprint(reg), { region, tagA, tagB }));
    CHECK(afterAnswerFootprint(reg).x >= region.right());

    // a ghost box in the way, a note stacked under the tags: still clear
    TalkRect const ghost { 400, 90, 120, 22 }, stacked { 204, 186, 150, 22 };
    std::vector<TalkRect> const mixed { tagA, tagB, ghost, stacked };
    auto mx = placeAfterAnswer(subject, mixed, boxes, 280.0f, 3, true);
    CHECK(!anyIntersects(afterAnswerFootprint(mx), mixed));
    CHECK(!anyIntersects(afterAnswerFootprint(mx), boxes));
}

void placementNeverCoversAnythingWhatEverTheScene()
{
    // surrounded on every side: past the rightmost thing in the way (the canvas edge), never on it
    TalkRect const subject { 300, 300, 80, 22 };
    std::vector<TalkRect> boxes { subject };
    for (float x = 0; x < 900; x += 120)
        for (float y = 0; y < 700; y += 60)
            if (!(x >= 240 && x < 420 && y >= 240 && y < 420)) boxes.push_back({ x, y, 110, 40 });
    auto g = placeAfterAnswer(subject, {}, boxes, 300.0f, 3, true);
    CHECK(!anyIntersects(afterAnswerFootprint(g), boxes));
    CHECK(g.side == AnswerSide::Edge);

    // a deterministic scatter of boxes and overlays: whatever the scene, nothing is covered
    unsigned seed = 12345;
    auto rnd = [&seed](int n) { seed = seed * 1664525u + 1013904223u; return static_cast<int>((seed >> 8) % static_cast<unsigned>(n)); };
    for (int scene = 0; scene < 300; ++scene) {
        TalkRect const sub { static_cast<float>(rnd(600)), static_cast<float>(rnd(400)), static_cast<float>(40 + rnd(120)), static_cast<float>(20 + rnd(100)) };
        std::vector<TalkRect> bx { sub };
        std::vector<TalkRect> ov;
        for (int i = 0, n = rnd(14); i < n; ++i) bx.push_back({ static_cast<float>(rnd(900)), static_cast<float>(rnd(600)), static_cast<float>(30 + rnd(160)), static_cast<float>(16 + rnd(60)) });
        for (int i = 0, n = rnd(8); i < n; ++i) ov.push_back({ static_cast<float>(rnd(900)), static_cast<float>(rnd(600)), static_cast<float>(30 + rnd(220)), static_cast<float>(16 + rnd(80)) });
        // a tag next to the subject, as the bridge puts one
        ov.push_back({ sub.right() + 14, sub.y, 120, 22 });
        bool const tab = rnd(2) == 0;
        auto g2 = placeAfterAnswer(sub, ov, bx, static_cast<float>(120 + rnd(200)), static_cast<std::size_t>(1 + rnd(6)), tab);
        auto const fp = afterAnswerFootprint(g2);
        CHECK(!anyIntersects(fp, bx));
        CHECK(!anyIntersects(fp, ov));
        if (anyIntersects(fp, bx) || anyIntersects(fp, ov)) break; // one broken scene is enough to read
    }
    // an empty canvas: right of the subject, as always
    auto free = placeAfterAnswer({ 100, 100, 80, 22 }, {}, { { 100, 100, 80, 22 } }, 200.0f, 1, true);
    CHECK(free.side == AnswerSide::Right);
    CHECK(free.head.x >= 180.0f + 8.0f && free.head.x <= 180.0f + 80.0f);
}

} // namespace

int main()
{
    marksRecordWhatTheEngineDid();
    marksAreBoundedAndCleaned();
    changedBackAndReusedAddresses();
    liveViewAndNarrowLines();
    ticksOnlyFromTheServersWord();
    rowsAreBounded();
    changeTextSaysSharedWordsOnce();
    talkLineLayoutAndChip();
    afterAnswerGeometryAndKeys();
    widgetOwnLineIsThePill();
    firstWordsCutAtAWord();
    wrapWordsKeepsWordsWhole();
    explainedRowSaysTheAnswersFirstWords();
    keysOnlyWhereThereIsSomethingToKeep();
    geometryWithoutTabAndLeftwards();
    placementAvoidsEveryOverlayAndBox();
    placementNeverCoversAnythingWhatEverTheScene();
    if (failures) {
        std::printf("talk_line_test: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("talk_line_test: ok\n");
    return 0;
}
