// Night 2026-12-03 (owner picture v37 "little tags on the box"): the JUCE-free rules of how the AI's tags LOOK (Source/Mcp/McpTagFace.h).
//  - shape = meaning on the canvas: changed = yellow square, warn = red triangle, info = blue circle (the old words keep their other shapes);
//  - an optional before / after is drawn bold ("cutoff 900 -> 2400 Hz") with the tag's text as the second line;
//  - the black MEASURED strip stands only when the tag says measured; "changed, not measured" is a dashed pale tag with a hollow square;
//  - after a minute the tag is grey and the strip reads "1 MIN AGO"; a tag with a running-out bar goes when the bar is out;
//  - when SHE edits the target box (its text is no longer what the tag saw, and the AI did not change it) the tag goes and a short red note
//    "you turned it to <new>" stays a few seconds;
//  - old payloads (a text and a kind) stay plain text tags of the old size.
// Build + run: scripts/test-bridge-safety.sh
#include "../../Source/Mcp/McpTagFace.h"

#include <cmath>
#include <cstdio>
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

using namespace mcp;
using namespace mcp::tagface;
using mcp::tags::AgeFacts;

namespace {

bool near(float a, float b) { return std::fabs(a - b) < 1e-3f; }

void shapesAreMeanings()
{
    CHECK(canvasTagOf("changed") == AiTag::Tweak); // yellow square
    CHECK(canvasTagOf("change") == AiTag::Tweak);
    CHECK(canvasTagOf("warn") == AiTag::Warn);     // red triangle
    CHECK(canvasTagOf("info") == AiTag::Info);     // blue circle
    CHECK(canvasTagOf("CHANGED") == AiTag::Tweak); // the case never matters
    // the other words keep their shapes
    CHECK(canvasTagOf("fact") == AiTag::Fact);
    CHECK(canvasTagOf("guess") == AiTag::Guess);
    CHECK(canvasTagOf("proposed") == AiTag::Proposed);
    CHECK(canvasTagOf("look") == AiTag::Look);
    CHECK(canvasTagOf("ask") == AiTag::Ask);
    CHECK(canvasTagOf("step") == AiTag::Step);
    CHECK(canvasTagOf("artist") == AiTag::None);   // her note is plain ink text
    CHECK(canvasTagOf("") == AiTag::Guess);        // an unmarked claim is never shown as measured
    CHECK(canvasTagOf("banana") == AiTag::Guess);
    // the three new shapes are small like the rest
    for (AiTag t : { AiTag::Tweak, AiTag::Warn, AiTag::Info })
        CHECK(aiGlyphSize(t) > 0.0f && aiGlyphSize(t) <= 10.0f);
    // the Copilot panel and the card keep language A (aiTagOf is untouched)
    CHECK(aiTagOf("changed") == AiTag::Changed);
    CHECK(aiTagOf("warn") == AiTag::Look);
    CHECK(aiTagOf("info") == AiTag::Guess);
}

void numbersAreShortAndHonest()
{
    CHECK(formatTweakNumber(900.0) == "900");
    CHECK(formatTweakNumber(2400.0) == "2400");
    CHECK(formatTweakNumber(-18.0) == "-18");
    CHECK(formatTweakNumber(0.35) == "0.35");
    CHECK(formatTweakNumber(0.3500001) == "0.35");
    CHECK(formatTweakNumber(1234.5) == "1234.5");
    CHECK(formatTweakNumber(0.0) == "0");
    CHECK(formatTweakNumber(-0.0) == "0");
    CHECK(formatTweakNumber(0.0004) == "0");       // under the third decimal: not a number the artist can hear
    CHECK(formatTweakNumber(1e9) == "1000000000");
    CHECK(formatTweakNumber(std::nan("")) == "");  // never printed
    CHECK(formatTweakNumber(HUGE_VAL) == "");
}

void theBoldLine()
{
    CHECK(composeTweakTitle("cutoff", "900", "2400", "Hz") == "cutoff 900 \xE2\x86\x92 2400 Hz"); // "->" is the arrow U+2192
    CHECK(composeTweakTitle("", "-18", "-12", "dB") == "-18 \xE2\x86\x92 -12 dB");                  // no name: just the move
    CHECK(composeTweakTitle("cutoff", "", "2400", "Hz") == "cutoff 2400 Hz");                       // no "before": the new value alone
    CHECK(composeTweakTitle("gain", "0.5", "0.35", "") == "gain 0.5 \xE2\x86\x92 0.35");
    CHECK(composeTweakTitle("cutoff", "900", "", "Hz").empty());                                    // no "after": no bold line from these fields
    CHECK(composeTweakTitle("", "", "", "").empty());
    // the words are cut so one tag never grows past a line
    auto const longName = std::string(100, 'x');
    CHECK(composeTweakTitle(longName, "1", "2", "").size() <= kTitleMaxBytes);
}

TagFaceFacts card(AiTag glyph, int measured)
{
    TagFaceFacts f;
    f.glyph = glyph;
    f.hasTitle = true;
    f.measured = measured;
    return f;
}

void oldPayloadsStayPlain()
{
    TagFaceFacts f; // a text and a kind: nothing of v37
    f.glyph = AiTag::Tweak;
    auto const look = tagLookOf(f, false, 5.0);
    CHECK(!look.card && !look.dashed && !look.strip && !look.bar && !look.redNote);
    // ... of the old size
    auto const s = tagSizeOf(f, 12, 0, 16.0f, 380.0f);
    CHECK(near(s.w, aiTagWidthPx(12) + 16.0f));
    CHECK(near(s.h, aiTagHeightPx));
}

void measuredHasItsStrip()
{
    auto const look = tagLookOf(card(AiTag::Tweak, 1), false, 3.0);
    CHECK(look.card && look.strip && look.stripText == "MEASURED");
    CHECK(!look.dashed && !look.hollowGlyph);
    // never a strip for a tag that does not say measured: -1 (not said) and 0 (not measured)
    CHECK(!tagLookOf(card(AiTag::Tweak, 0), false, 3.0).strip);
    CHECK(!tagLookOf(card(AiTag::Tweak, -1), false, 3.0).strip);
    CHECK(!tagLookOf(card(AiTag::Warn, -1), false, 3.0).strip);
    CHECK(!tagLookOf(card(AiTag::Info, 0), false, 3.0).strip);
}

void changedNotMeasuredIsDashed()
{
    for (int m : { 0, -1 }) {
        auto const look = tagLookOf(card(AiTag::Tweak, m), false, 3.0);
        CHECK(look.card && look.dashed && look.hollowGlyph && !look.strip);
    }
    // a warning or a note is not "changed": solid whatever its measurement
    CHECK(!tagLookOf(card(AiTag::Warn, 0), false, 3.0).dashed);
    CHECK(!tagLookOf(card(AiTag::Info, -1), false, 3.0).dashed);
    // a measured change is solid
    CHECK(!tagLookOf(card(AiTag::Tweak, 1), false, 3.0).dashed);
}

void anOldTagIsGreyAndSaysHowOld()
{
    auto const old = tagLookOf(card(AiTag::Tweak, 1), true, 60.0);
    CHECK(old.strip && old.stripText == "1 MIN AGO" && old.hollowGlyph);
    CHECK(tagLookOf(card(AiTag::Tweak, 1), true, 125.0).stripText == "2 MIN AGO");
    CHECK(tagLookOf(card(AiTag::Tweak, 1), true, 3600.0 * 2.0 + 5.0).stripText == "2 H AGO");
    CHECK(tagLookOf(card(AiTag::Tweak, 1), true, 20.0).stripText == "MOMENTS AGO"); // a custom early grey (< 1 min)
    // an unmeasured old tag has no strip to age (it never said measured)
    CHECK(!tagLookOf(card(AiTag::Tweak, 0), true, 90.0).strip);
    // a tag that is not grey says MEASURED however old the clock reads
    CHECK(tagLookOf(card(AiTag::Tweak, 1), false, 59.0).stripText == "MEASURED");
}

void aRunningOutBar()
{
    auto f = card(AiTag::Info, -1);
    f.lifeS = 30.0;
    auto const look = tagLookOf(f, false, 5.0);
    CHECK(look.card && look.bar);
    CHECK(near(lifeLeft(0.0, 30.0), 1.0f));
    CHECK(near(lifeLeft(15.0, 30.0), 0.5f));
    CHECK(near(lifeLeft(30.0, 30.0), 0.0f));
    CHECK(near(lifeLeft(99.0, 30.0), 0.0f));
    CHECK(near(lifeLeft(-5.0, 30.0), 1.0f)); // a tag from the future is full
    CHECK(near(lifeLeft(5.0, 0.0), 1.0f));   // no life set: never runs out
    CHECK(!lifeIsOver(29.9, 30.0));
    CHECK(lifeIsOver(30.0, 30.0));
    CHECK(!lifeIsOver(1000.0, 0.0));         // no life set: never over
    CHECK(near(static_cast<float>(lifeFromMs(30000.0)), 30.0f));
    CHECK(lifeFromMs(-1.0) == 0.0 && lifeFromMs(std::nan("")) == 0.0 && lifeFromMs(0.0) == 0.0);
    CHECK(near(static_cast<float>(lifeFromMs(10.0)), static_cast<float>(kMinLifeS)));      // too short to read: the least
    CHECK(near(static_cast<float>(lifeFromMs(1e9)), static_cast<float>(kMaxLifeS)));       // an hour at most is fine, never forever
}

void sizesAreOneFunction()
{
    // plain tag: exactly the old frame
    TagFaceFacts plain;
    plain.glyph = AiTag::Guess;
    auto const p = tagSizeOf(plain, 20, 0, 16.0f, 380.0f);
    CHECK(near(p.w, aiTagWidthPx(20) + 16.0f) && near(p.h, aiTagHeightPx));
    // a long plain text is cut at the same maximum as before
    CHECK(near(tagSizeOf(plain, 400, 0, 16.0f, 380.0f).w, 380.0f));
    // a card: two lines are taller than one, the strip and the bar add their own height
    auto one = card(AiTag::Tweak, 0);
    auto const a = tagSizeOf(one, 22, 0, 16.0f, 380.0f);
    auto const b = tagSizeOf(one, 22, 18, 16.0f, 380.0f);
    CHECK(b.h > a.h);
    auto measured = card(AiTag::Tweak, 1);
    CHECK(tagSizeOf(measured, 22, 18, 16.0f, 380.0f).h > b.h);
    auto timed = card(AiTag::Info, -1);
    timed.lifeS = 30.0;
    CHECK(tagSizeOf(timed, 22, 18, 16.0f, 380.0f).h > tagSizeOf(card(AiTag::Info, -1), 22, 18, 16.0f, 380.0f).h);
    // the width follows the wider of the two lines, plus the glyph, the bar and the close cross; never past the maximum
    CHECK(tagSizeOf(one, 30, 5, 16.0f, 380.0f).w > tagSizeOf(one, 10, 5, 16.0f, 380.0f).w);
    CHECK(tagSizeOf(one, 400, 400, 16.0f, 380.0f).w <= 380.0f);
    // her red note is a plain line (no card)
    TagFaceFacts note;
    note.glyph = AiTag::None;
    note.turned = true;
    auto const n = tagSizeOf(note, 22, 0, 16.0f, 380.0f);
    CHECK(near(n.h, aiTagHeightPx));
}

void herRedNote()
{
    TagFaceFacts f;
    f.glyph = AiTag::None;
    f.turned = true;
    auto const look = tagLookOf(f, false, 1.0);
    CHECK(look.redNote && !look.card && !look.strip);
    CHECK(turnedWords("lop~ 2400", "lop~ 1800") == "you turned it to 1800");
    CHECK(turnedWords("lop~ 2400", "hip~ 2400") == "you turned it to hip~");
    CHECK(turnedWords("*~ 0.5", "*~ 0.35") == "you turned it to 0.35");
    CHECK(turnedWords("lop~ 900", "lop~ 900 5") == "you turned it to 5");   // a longer text: its new last word
    CHECK(turnedWords("lop~ 900 5", "lop~ 900") == "you turned it to 900"); // a shorter one: its last word
    CHECK(turnedWords("lop~ 900", "") == "you turned it to nothing");
    CHECK(turnedWords("a", "b").find("you turned it to") == 0);
    CHECK(kTurnedNoteS >= 3.0 && kTurnedNoteS <= 10.0); // "a few seconds"
}

void watchingTheBox()
{
    using V = WatchVerdict;
    // nothing changed
    CHECK(watchVerdict("lop~ 2400", "lop~ 2400", {}) == V::Same);
    // she changed it: the tag goes, the note stays
    CHECK(watchVerdict("lop~ 2400", "lop~ 1800", {}) == V::HerEdit);
    // the AI changed it after the tag (its own mark says so): the tag's snapshot follows, no note
    CHECK(watchVerdict("lop~ 2400", "lop~ 1800", { "lop~ 1800" }) == V::AiChanged);
    // the AI's mark is of another text: still hers
    CHECK(watchVerdict("lop~ 2400", "lop~ 1800", { "lop~ 3000" }) == V::HerEdit);
    // nothing to compare (no snapshot): never a verdict against her
    CHECK(watchVerdict("", "lop~ 1800", {}) == V::Same);
}

void whenThingsHappen()
{
    // the next moment a tag changes its face: grey, its strip's minute, its bar, its end
    std::vector<AgeFacts> items { { 0.0, 60.0, false } };
    auto const t = nextFaceEventAt(items, 10.0, [](AgeFacts const& a) { return FaceTimes { a.madeAt, a.greyAfter, a.artist, -1, 0.0, false }; });
    CHECK(t && near(static_cast<float>(*t), 60.0f)); // grey at 60 s
    // a measured grey tag's strip changes at each minute
    auto const m = nextFaceEventAt(items, 61.0, [](AgeFacts const& a) { return FaceTimes { a.madeAt, a.greyAfter, a.artist, 1, 0.0, false }; });
    CHECK(m && near(static_cast<float>(*m), 120.0f));
    // a bar animates: the next event is soon (a frame), until the life is over
    auto const b = nextFaceEventAt(items, 10.0, [](AgeFacts const& a) { return FaceTimes { a.madeAt, 0.0, a.artist, -1, 30.0, false }; });
    CHECK(b && *b > 10.0 && *b <= 10.0 + kBarFrameS + 1e-6);
    // ... and its end is the last: at 30 s the tag goes
    auto const e = nextFaceEventAt(items, 29.99, [](AgeFacts const& a) { return FaceTimes { a.madeAt, 0.0, a.artist, -1, 30.0, false }; });
    CHECK(e && *e <= 30.0 + 1e-6);
    // the box is watched: a poll every kWatchPollS
    auto const w = nextFaceEventAt(items, 10.0, [](AgeFacts const& a) { return FaceTimes { a.madeAt, 0.0, a.artist, -1, 0.0, true }; });
    CHECK(w && near(static_cast<float>(*w), static_cast<float>(10.0 + kWatchPollS)));
    // nothing to wait for: no timer at all
    auto const none = nextFaceEventAt(items, 10.0, [](AgeFacts const& a) { return FaceTimes { a.madeAt, 0.0, a.artist, -1, 0.0, false }; });
    CHECK(!none);
    // her own note never greys (it has no clock of its own either)
    std::vector<AgeFacts> hers { { 0.0, 60.0, true } };
    CHECK(!nextFaceEventAt(hers, 10.0, [](AgeFacts const& a) { return FaceTimes { a.madeAt, a.greyAfter, a.artist, 1, 0.0, false }; }));
}

void theCanvasRepaintsOnlyForAChangedFace()
{
    auto const facts = [](FaceTimes const& f) { return f; };
    // grey crossed between the two moments
    std::vector<FaceTimes> plain { { 0.0, 60.0, false, -1, 0.0, false } };
    CHECK(faceChangedBetween(plain, 59.0, 60.5, facts));
    CHECK(!faceChangedBetween(plain, 10.0, 20.0, facts));   // nothing happened
    CHECK(!faceChangedBetween(plain, 61.0, 90.0, facts));   // already grey, not measured: no strip to age
    // a measured grey tag's strip reads a new minute
    std::vector<FaceTimes> measured { { 0.0, 60.0, false, 1, 0.0, false } };
    CHECK(faceChangedBetween(measured, 119.0, 121.0, facts));
    CHECK(!faceChangedBetween(measured, 70.0, 100.0, facts));
    // a bar moves all the time; a watched box alone is no change
    std::vector<FaceTimes> bar { { 0.0, 0.0, false, -1, 30.0, false } };
    CHECK(faceChangedBetween(bar, 10.0, 10.2, facts));
    std::vector<FaceTimes> watched { { 0.0, 0.0, false, -1, 0.0, true } };
    CHECK(!faceChangedBetween(watched, 10.0, 10.5, facts));
    // her note never has a clock of its own
    std::vector<FaceTimes> hers { { 0.0, 60.0, true, 1, 30.0, true } };
    CHECK(!faceChangedBetween(hers, 0.0, 100.0, facts));
}

} // namespace

int main()
{
    shapesAreMeanings();
    numbersAreShortAndHonest();
    theBoldLine();
    oldPayloadsStayPlain();
    measuredHasItsStrip();
    changedNotMeasuredIsDashed();
    anOldTagIsGreyAndSaysHowOld();
    aRunningOutBar();
    sizesAreOneFunction();
    herRedNote();
    watchingTheBox();
    whenThingsHappen();
    theCanvasRepaintsOnlyForAChangedFace();
    if (failures) {
        std::printf("tag_face_test: %d FAILED\n", failures);
        return 1;
    }
    std::printf("tag_face_test: ok\n");
    return 0;
}
