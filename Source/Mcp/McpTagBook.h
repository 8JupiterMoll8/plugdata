/*
 // Copyright (c) 2026 PlugData MCP Team
 // For information on usage and redistribution, and for a DISCLAIMER OF ALL
 // WARRANTIES, see the file, "LICENSE.txt," in this distribution.
*/
#pragma once

// The tag book (fork night B, 2026-11-29; pictures docs/research/ai-midi-face-v5/v37 and v39): the JUCE-free rules of the AI's tags
// on the canvas. Tested by Tests/mcp/tag_book_test.cpp.
//
//  - WHICH tags a /pd/ai_annotate call leaves standing (its optional 4th argument, the mode word):
//      (none) | replace  today's meaning, the whole list replaced (an older server, unchanged);
//      replace_ai        every AI tag replaced by the list, the artist's own notes (kind "artist") KEPT;
//      merge | append    keyed: each item replaces the AI tags of its key (its "key", else its target) and an item without
//                        text removes them; everything else stays. Her notes are never touched, not even on the same box.
//    Any other word is refused (a typo must never be read as "replace everything").
//  - HOW OLD a tag is: an AI tag turns grey after its time (60 s, or the item's greyAfterMs), drawn calmer. Her note never
//    does. "An old tag is not proof" (v37).
//  - CALM (the overlay panel's one switch): every AI tag but the newest is drawn grey, and the other AI layers at kCalmAlpha.
//  - A MEASUREMENT writes its own tag: the words come from the meter's own numbers (measuredTag) and every tool tag on one
//    box shares one key (toolTagKey), so the newest tool word on a box replaces the last one.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mcp::tags {

enum class AnnotateMode { Replace, ReplaceAi, Merge };

/** The mode word of /pd/ai_annotate. Empty = Replace (an older server sends none). Case does not matter; nothing is trimmed. */
inline std::optional<AnnotateMode> parseAnnotateMode(std::string_view word)
{
    std::string w(word);
    for (auto& c : w)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (w.empty() || w == "replace") return AnnotateMode::Replace;
    if (w == "replace_ai") return AnnotateMode::ReplaceAi;
    if (w == "merge" || w == "append") return AnnotateMode::Merge;
    return std::nullopt;
}

/** At most this many AI tags stand on one canvas after a merge (the oldest AI tag goes first; hers never count, never go). */
constexpr std::size_t kMaxAiTags = 32;

/** One item of a call: its key (an item's "key", else its target; empty = a free tag at x, y) and the note to put there
 *  (nullopt = take the AI tags of this key away). */
template <typename Note>
struct TagEdit {
    std::string key;
    std::optional<Note> note;
};

/** The canvas's tags after one call. `isArtist(note)` tells her notes; `keyOf(note)` a note's key. Order: what stays keeps
 *  its place, the new tags come last in the order given. */
template <typename Note, typename IsArtist, typename KeyOf>
std::vector<Note> applyTagEdits(std::vector<Note> const& existing, std::vector<TagEdit<Note>> const& edits, AnnotateMode mode,
    IsArtist&& isArtist, KeyOf&& keyOf, std::size_t maxAiTags = kMaxAiTags)
{
    std::vector<Note> out;
    if (mode == AnnotateMode::Replace) {
        for (auto const& e : edits)
            if (e.note) out.push_back(*e.note);
        return out;
    }
    if (mode == AnnotateMode::ReplaceAi) {
        for (auto const& n : existing)
            if (isArtist(n)) out.push_back(n);
        for (auto const& e : edits)
            if (e.note) out.push_back(*e.note);
        return out;
    }
    out = existing;
    for (auto const& e : edits) {
        if (!e.key.empty())
            out.erase(std::remove_if(out.begin(), out.end(), [&](Note const& n) { return !isArtist(n) && std::string(keyOf(n)) == e.key; }),
                out.end());
        if (e.note) out.push_back(*e.note);
    }
    std::size_t ai = 0;
    for (auto const& n : out)
        if (!isArtist(n)) ++ai;
    for (auto it = out.begin(); ai > maxAiTags && it != out.end();) {
        if (!isArtist(*it)) {
            it = out.erase(it);
            --ai;
        } else {
            ++it;
        }
    }
    return out;
}

// ------------------------------------------------------------------------------------------------------------------ age

constexpr double kDefaultGreyAfterS = 60.0; // "after a minute grey" (v37 b)
constexpr double kMinGreyAfterS = 5.0;      // a tag greyer than this could not be read
constexpr double kMaxGreyAfterS = 3600.0;
constexpr float kAgedAlpha = 0.45f;         // an old tag's shape; its words go grey
constexpr float kCalmAlpha = 0.4f;          // calm: regions, ghosts and marks

/** An item's greyAfterMs as seconds: negative = not given (60 s); 0 = never grey; else 5 s .. 1 h. */
inline double greyAfterFromMs(double ms)
{
    if (!std::isfinite(ms) || ms < 0.0) return kDefaultGreyAfterS;
    if (ms == 0.0) return 0.0;
    return std::clamp(ms / 1000.0, kMinGreyAfterS, kMaxGreyAfterS);
}

/** Is a tag made at `madeAt` (s) grey at `now` (s)? Never for her note, never when greyAfter <= 0; a tag from the future is new. */
inline bool tagIsGrey(double now, double madeAt, double greyAfter, bool artist)
{
    if (artist || !(greyAfter > 0.0)) return false;
    double const age = now - madeAt;
    return age >= greyAfter;
}

struct AgeFacts {
    double madeAt = 0.0;
    double greyAfter = kDefaultGreyAfterS;
    bool artist = false;
};

/** The next moment (s) after `now` when one of `items` turns grey, or nothing (no timer is needed). */
template <typename Items, typename Facts>
std::optional<double> nextGreyAt(Items const& items, double now, Facts&& facts)
{
    std::optional<double> next;
    for (auto const& item : items) {
        AgeFacts const f = facts(item);
        if (f.artist || !(f.greyAfter > 0.0)) continue;
        double const at = f.madeAt + f.greyAfter;
        if (at <= now) continue;
        if (!next || at < *next) next = at;
    }
    return next;
}

/** Is a tag drawn grey? Her note: never. Else when it is old, or when calm is on and it is not the newest AI tag. */
inline bool drawGrey(bool aged, bool calm, bool newest, bool artist)
{
    if (artist) return false;
    if (aged) return true;
    return calm && !newest;
}

/** The index of the newest AI tag (the last one that is not hers), or -1. */
template <typename Note, typename IsArtist>
int newestAiTag(std::vector<Note> const& notes, IsArtist&& isArtist)
{
    for (int i = static_cast<int>(notes.size()) - 1; i >= 0; --i)
        if (!isArtist(notes[static_cast<std::size_t>(i)])) return i;
    return -1;
}

// ------------------------------------------------------------------------------------------------------- measurement

constexpr float kAudibleDb = -60.0f; // audible = a measured peak above -60 dBFS (the house rule)
constexpr float kSilentDb = -100.0f; // at or under this the meter read nothing at all

struct MeasuredTag {
    std::string text;
    std::string kind; // fact (measured in this window) | guess (the window never ran: no number)
};

/** The words a meter read puts on the box that fired: only what was measured, and said as what it is (the MASTER's peak in the
 *  window, which also holds whatever else played; review L: never "this box is -12 dB"). */
inline MeasuredTag measuredTag(bool windowRan, float peakDb)
{
    if (!windowRan || !std::isfinite(peakDb)) return { "fired: not measured", "guess" };
    if (peakDb <= kSilentDb) return { "fired: master silent", "fact" };
    auto const db = static_cast<long>(std::lround(peakDb));
    std::string text = "fired: master " + std::to_string(db) + " dB";
    if (peakDb <= kAudibleDb) text += ", under -60";
    return { text, "fact" };
}

/** The key every tool tag on one box shares (a measurement, the server's auto tags): the newest word on a box replaces the last. */
inline std::string toolTagKey(std::string_view tempId)
{
    if (tempId.empty()) return {};
    return "tool:" + std::string(tempId);
}

/** A tempId as the bridge hands them out: 1..128 printable characters, no blank. */
inline bool plausibleTempId(std::string_view id)
{
    if (id.empty() || id.size() > 128) return false;
    for (char const c : id)
        if (!std::isgraph(static_cast<unsigned char>(c))) return false;
    return true;
}

} // namespace mcp::tags
