// Unit tests for the tag book (Source/Mcp/McpTagBook.h), JUCE-free (fork night B, 2026-11-29: "her notes never wiped"):
//  - the mode word of /pd/ai_annotate: none / "replace" = today's whole-list replace; "replace_ai" = every AI tag replaced,
//    the artist's own notes kept; "merge" / "append" = keyed by target (or an item's own key), the rest kept; anything
//    else is refused (a typo never wipes her notes);
//  - merge: an item replaces the AI tags of its key only; a removal (no text) takes them away; her notes are never touched,
//    not even on the same box; the AI tags are capped (the oldest AI tag goes first, never one of hers);
//  - age: an AI tag turns grey after its time (60 s unless the item says), the artist's own note never does; the next
//    moment a tag greys (for the one-shot repaint timer); calm greys every AI tag but the newest;
//  - a measurement writes its own tag: the words from the meter's numbers (what was measured, never more), the kind
//    (fact when the window ran, guess when it did not), and the key all tool tags on one box share.
// Build + run: scripts/test-bridge-safety.sh
#include "../../Source/Mcp/McpTagBook.h"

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

namespace {

struct Note {
    std::string key;
    std::string text;
    bool artist = false;
    bool operator==(Note const& o) const { return key == o.key && text == o.text && artist == o.artist; }
};

auto const isArtist = [](Note const& n) { return n.artist; };
auto const keyOf = [](Note const& n) { return n.key; };

using Edit = mcp::tags::TagEdit<Note>;

Edit put(std::string key, std::string text) { return Edit { key, Note { key, std::move(text), false } }; }
Edit drop(std::string key) { return Edit { std::move(key), std::nullopt }; }
Note hers(std::string key, std::string text) { return Note { std::move(key), std::move(text), true }; }
Note ours(std::string key, std::string text) { return Note { std::move(key), std::move(text), false }; }

void modeWords()
{
    using mcp::tags::AnnotateMode;
    using mcp::tags::parseAnnotateMode;
    CHECK(parseAnnotateMode("") == AnnotateMode::Replace); // an older server sends no mode: today's behaviour
    CHECK(parseAnnotateMode("replace") == AnnotateMode::Replace);
    CHECK(parseAnnotateMode("replace_ai") == AnnotateMode::ReplaceAi);
    CHECK(parseAnnotateMode("merge") == AnnotateMode::Merge);
    CHECK(parseAnnotateMode("append") == AnnotateMode::Merge);
    CHECK(parseAnnotateMode("MERGE") == AnnotateMode::Merge);
    CHECK(!parseAnnotateMode("mrege").has_value()); // a typo is refused, never read as "replace everything"
    CHECK(!parseAnnotateMode("replace ").has_value());
}

void replaceIsTodaysWholeList()
{
    std::vector<Note> const before { hers("osc_1", "my note"), ours("lop_2", "old") };
    auto const after = mcp::tags::applyTagEdits(before, { put("lop_2", "new") }, mcp::tags::AnnotateMode::Replace, isArtist, keyOf);
    CHECK(after == (std::vector<Note> { ours("lop_2", "new") })); // unchanged meaning for older servers
    auto const cleared = mcp::tags::applyTagEdits(before, {}, mcp::tags::AnnotateMode::Replace, isArtist, keyOf);
    CHECK(cleared.empty());
}

void replaceAiKeepsHerNotes()
{
    std::vector<Note> const before { ours("a", "x"), hers("osc_1", "my note"), ours("b", "y") };
    auto const after = mcp::tags::applyTagEdits(before, { put("c", "z") }, mcp::tags::AnnotateMode::ReplaceAi, isArtist, keyOf);
    CHECK(after == (std::vector<Note> { hers("osc_1", "my note"), ours("c", "z") }));
    auto const cleared = mcp::tags::applyTagEdits(before, {}, mcp::tags::AnnotateMode::ReplaceAi, isArtist, keyOf);
    CHECK(cleared == (std::vector<Note> { hers("osc_1", "my note") })); // "clear" never takes hers
    // a removal item in replace_ai is simply nothing to add
    auto const withDrop = mcp::tags::applyTagEdits(before, { drop("a") }, mcp::tags::AnnotateMode::ReplaceAi, isArtist, keyOf);
    CHECK(withDrop == (std::vector<Note> { hers("osc_1", "my note") }));
}

void mergeReplacesOnlyItsKey()
{
    std::vector<Note> const before { ours("lop_2", "900 -> 2400 Hz"), hers("lop_2", "keep it dark"), ours("osc_1", "saw") };
    auto const after = mcp::tags::applyTagEdits(before, { put("lop_2", "2400 -> 1800 Hz") }, mcp::tags::AnnotateMode::Merge, isArtist, keyOf);
    // her note on the very same box stays; the AI's old words on that box go; the other box is untouched; new at the end
    CHECK(after == (std::vector<Note> { hers("lop_2", "keep it dark"), ours("osc_1", "saw"), ours("lop_2", "2400 -> 1800 Hz") }));
}

void mergeRemovalTakesOnlyAiTags()
{
    std::vector<Note> const before { ours("lop_2", "x"), hers("lop_2", "mine"), ours("osc_1", "y") };
    auto const after = mcp::tags::applyTagEdits(before, { drop("lop_2"), drop("nobody") }, mcp::tags::AnnotateMode::Merge, isArtist, keyOf);
    CHECK(after == (std::vector<Note> { hers("lop_2", "mine"), ours("osc_1", "y") }));
}

void mergeEmptyKeyAppends()
{
    // an item with no target and no key (a tag at x, y) is only ever added, never matched with another
    std::vector<Note> const before { ours("", "free 1") };
    auto const after = mcp::tags::applyTagEdits(before, { Edit { "", Note { "", "free 2", false } }, Edit { "", std::nullopt } },
        mcp::tags::AnnotateMode::Merge, isArtist, keyOf);
    CHECK(after == (std::vector<Note> { ours("", "free 1"), ours("", "free 2") }));
}

void mergeCapsAiTagsNeverHers()
{
    std::vector<Note> before;
    before.push_back(hers("h1", "mine first"));
    for (int i = 0; i < 5; ++i)
        before.push_back(ours("k" + std::to_string(i), "t"));
    before.push_back(hers("h2", "mine last"));
    auto const after = mcp::tags::applyTagEdits(before, { put("new", "n") }, mcp::tags::AnnotateMode::Merge, isArtist, keyOf, 4);
    // 6 AI tags against a cap of 4: the two oldest AI tags go, both of hers stay where they were
    CHECK(after == (std::vector<Note> { hers("h1", "mine first"), ours("k2", "t"), ours("k3", "t"), ours("k4", "t"), hers("h2", "mine last"),
                       ours("new", "n") }));
    CHECK(mcp::tags::kMaxAiTags >= 16);
}

void ageGreysAiTagsOnly()
{
    using mcp::tags::tagIsGrey;
    CHECK(!tagIsGrey(10.0, 0.0, 60.0, false));
    CHECK(tagIsGrey(60.0, 0.0, 60.0, false));
    CHECK(tagIsGrey(200.0, 100.0, 60.0, false));
    CHECK(!tagIsGrey(1.0e6, 0.0, 60.0, true)); // her note never greys
    CHECK(!tagIsGrey(1.0e6, 0.0, 0.0, false)); // 0 (or less) = never grey
    CHECK(!tagIsGrey(1.0e6, 0.0, -5.0, false));
    // a clock that went backwards (or a tag stamped in the future) is new, not old
    CHECK(!tagIsGrey(5.0, 10.0, 60.0, false));
    CHECK(mcp::tags::kDefaultGreyAfterS == 60.0);
    CHECK(mcp::tags::greyAfterFromMs(-1.0) == mcp::tags::kDefaultGreyAfterS); // not given
    CHECK(mcp::tags::greyAfterFromMs(30000.0) == 30.0);
    CHECK(mcp::tags::greyAfterFromMs(0.0) == 0.0);          // "never grey" asked on purpose
    CHECK(mcp::tags::greyAfterFromMs(1.0e12) == 3600.0);     // capped at an hour
    CHECK(mcp::tags::greyAfterFromMs(500.0) == 5.0);         // floored: never grey before 5 s (it could not be read)
}

void nextGreyMoment()
{
    using mcp::tags::nextGreyAt;
    struct T { double t; double after; bool artist; };
    std::vector<T> const tags { { 0.0, 60.0, false }, { 30.0, 60.0, false }, { 0.0, 10.0, true }, { 50.0, 0.0, false } };
    auto const pick = [](T const& x) { return mcp::tags::AgeFacts { x.t, x.after, x.artist }; };
    // at 20 s: the first greys at 60, the second at 90; hers and the never-grey one do not count
    auto const n = nextGreyAt(tags, 20.0, pick);
    CHECK(n.has_value() && *n == 60.0);
    auto const later = nextGreyAt(tags, 61.0, pick);
    CHECK(later.has_value() && *later == 90.0);
    CHECK(!nextGreyAt(tags, 95.0, pick).has_value()); // all grey already: no timer
}

void calmGreysAllButTheNewest()
{
    using mcp::tags::drawGrey;
    // not calm: only age decides
    CHECK(!drawGrey(false, false, false, false));
    CHECK(drawGrey(true, false, false, false));
    // calm: every AI tag but the newest is grey; the newest keeps its colour while it is young; hers never
    CHECK(drawGrey(false, true, false, false));
    CHECK(!drawGrey(false, true, true, false));
    CHECK(drawGrey(true, true, true, false));
    CHECK(!drawGrey(true, true, false, true));
    CHECK(mcp::tags::kCalmAlpha > 0.2f && mcp::tags::kCalmAlpha < 0.6f);
}

void newestAiIndex()
{
    std::vector<Note> const notes { ours("a", "1"), hers("b", "2"), ours("c", "3"), hers("d", "4") };
    CHECK(mcp::tags::newestAiTag(notes, isArtist) == 2);
    std::vector<Note> const onlyHers { hers("b", "2") };
    CHECK(mcp::tags::newestAiTag(onlyHers, isArtist) == -1);
}

void measuredTagWords()
{
    using mcp::tags::measuredTag;
    auto const loud = measuredTag(true, -12.4f);
    CHECK(loud.text == "fired: master -12 dB");
    CHECK(loud.kind == "fact");
    auto const quiet = measuredTag(true, -100.0f);
    CHECK(quiet.text == "fired: master silent");
    CHECK(quiet.kind == "fact");
    auto const low = measuredTag(true, -70.0f);
    CHECK(low.text == "fired: master -70 dB, under -60");
    auto const none = measuredTag(false, -12.0f); // the window never ran: no number may be shown
    CHECK(none.text == "fired: not measured");
    CHECK(none.kind == "guess");
    CHECK(mcp::tags::toolTagKey("lop_2") == "tool:lop_2");
    CHECK(mcp::tags::toolTagKey("") == "");
}

void tempIdCheck()
{
    using mcp::tags::plausibleTempId;
    CHECK(plausibleTempId("lop_2"));
    CHECK(plausibleTempId("ai_midi5_gfx_8"));
    CHECK(!plausibleTempId(""));
    CHECK(!plausibleTempId("a b"));
    CHECK(!plausibleTempId(std::string(200, 'x')));
}

} // namespace

int main()
{
    modeWords();
    replaceIsTodaysWholeList();
    replaceAiKeepsHerNotes();
    mergeReplacesOnlyItsKey();
    mergeRemovalTakesOnlyAiTags();
    mergeEmptyKeyAppends();
    mergeCapsAiTagsNeverHers();
    ageGreysAiTagsOnly();
    nextGreyMoment();
    calmGreysAllButTheNewest();
    newestAiIndex();
    measuredTagWords();
    tempIdCheck();
    if (failures != 0) {
        std::printf("tag_book_test: %d FAILED\n", failures);
        return 1;
    }
    std::printf("tag_book_test: OK\n");
    return 0;
}
