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
    CHECK(g.bubble.x + g.bubble.w * 0.5f == cx && g.tab.x + g.tab.w * 0.5f == cx);
    for (int i = 0; i < kTabKeys; ++i) {
        auto r = answerKeyRect(g.tab, i);
        CHECK(answerKeyAt(g.tab, r.x + 5, r.y + 5) == static_cast<AnswerKey>(i + 1));
    }
    CHECK(answerKeyAt(g.tab, g.tab.x + 1, g.tab.y + 1) == AnswerKey::None); // the plate's rim is no key
    CHECK(answerKeyAt(g.tab, g.tab.x - 5, g.tab.y + 10) == AnswerKey::None);
    CHECK(answerKeyPrompt(AnswerKey::No) != nullptr && answerKeyPrompt(AnswerKey::Another) != nullptr);
    CHECK(answerKeyPrompt(AnswerKey::Keep) == nullptr && answerKeyPrompt(AnswerKey::Words) == nullptr);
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
    if (failures) {
        std::printf("talk_line_test: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("talk_line_test: ok\n");
    return 0;
}
