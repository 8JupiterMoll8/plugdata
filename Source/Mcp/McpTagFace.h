/*
 // Copyright (c) 2026 PlugData MCP Team
 // For information on usage and redistribution, and for a DISCLAIMER OF ALL
 // WARRANTIES, see the file, "LICENSE.txt," in this distribution.
*/
#pragma once

// How the AI's tags LOOK on the canvas (night 2026-12-03, the owner's picture v37 "little tags on the box": the answer sits on the box the AI
// touched). JUCE-free, unit-tested by Tests/mcp/tag_face_test.cpp. The wire format is in docs/mcp-bridge/NIGHT-1203-WIRE.md.
//
//  - SHAPE = MEANING: changed = a yellow square ("Alphi changed it"), warn = a red triangle ("something is wrong"), info = a blue circle
//    ("good to know"). The other words keep their shapes (canvasTagOf).
//  - A tag that carries a bold line (a title, or a before -> after: "cutoff 900 -> 2400 Hz"), a `measured` word or a running-out bar is a CARD
//    (the v37 look: white, an ink frame, a bar in the kind's colour on the left, the bold line, the text as the second line). A tag of an old
//    payload (a text and a kind) is the plain text tag it always was, of the old size.
//  - MEASURED: the black strip under a card stands ONLY when the tag says measured. A change that is not measured (or says nothing) is a
//    dashed pale tag with a hollow square ("changed / not measured"): never a number without a measurement.
//  - AGE: after a minute (or the tag's own time) the card is grey and its strip reads "1 MIN AGO" ("an old tag is not proof").
//  - A tag with a LIFE has a bar that runs out under it and goes when the bar is out ("solo 30 s").
//  - HER EDIT: a tag that watches its box keeps the box's text as the AI saw it; when the text is no longer that and the AI did not change it
//    (its own marks say so), SHE did: the tag goes, a short red note "you turned it to <new>" stays a few seconds.
//  - WHEN: nextFaceEventAt is the one clock: the next moment a tag changes its face (grey, a strip's minute, a bar frame, a life's end) or a
//    watched box is looked at again; nothing else wakes the canvas.

#include "McpAiStyle.h"
#include "McpTagBook.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mcp::tagface {

// ------------------------------------------------------------------------------------------------------------------ shape

/** The shape of a tag on the canvas by its kind word. changed / change = Tweak, warn = Warn, info = Info; every other word is aiTagOf's
 *  (fact, guess, proposed, look, ask, step, artist = none; anything unknown or empty = guess: an unmarked claim is never shown as measured). */
inline AiTag canvasTagOf(std::string_view kind)
{
    auto const k = aistyle_detail::lower(kind);
    if (k == "changed" || k == "change") return AiTag::Tweak;
    if (k == "warn") return AiTag::Warn;
    if (k == "info") return AiTag::Info;
    return aiTagOf(kind);
}

// ------------------------------------------------------------------------------------------------------------------ words

constexpr std::size_t kTitleMaxBytes = 80; // the bold line (a line, never a paragraph)
constexpr std::size_t kTokenMaxBytes = 24; // a value in "you turned it to <new>"

namespace detail {

/** `s` cut at `limit` bytes on a UTF-8 character boundary. */
inline std::string cutUtf8(std::string_view s, std::size_t limit)
{
    if (s.size() <= limit) return std::string(s);
    std::size_t end = limit;
    while (end > 0 && (static_cast<unsigned char>(s[end]) & 0xC0) == 0x80) --end;
    return std::string(s.substr(0, end));
}

} // namespace detail

/** A number as the artist reads it: no exponent, at most three decimals, no trailing zeros ("2400", "0.35", "-18"). NaN and infinity: nothing. */
inline std::string formatTweakNumber(double v)
{
    if (!std::isfinite(v)) return {};
    if (std::fabs(v) < 0.0005) return "0";
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.3f", v);
    std::string s(buf);
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    return s == "-0" ? std::string("0") : s;
}

/** The bold line of a tweak tag: "<param> <before> -> <after> <unit>" (U+2192). Without `before` the new value alone ("<param> <after> <unit>");
 *  without `after` nothing (these fields then say nothing); cut at kTitleMaxBytes. */
inline std::string composeTweakTitle(std::string_view param, std::string_view before, std::string_view after, std::string_view unit)
{
    if (after.empty()) return {};
    std::string s;
    if (!param.empty()) s += std::string(param) + " ";
    if (!before.empty()) s += std::string(before) + " \xE2\x86\x92 ";
    s += std::string(after);
    if (!unit.empty()) s += " " + std::string(unit);
    return detail::cutUtf8(s, kTitleMaxBytes);
}

// ------------------------------------------------------------------------------------------------------------------ the face

struct TagFaceFacts {
    AiTag glyph = AiTag::Guess; // canvasTagOf(kind)
    bool hasTitle = false;      // a bold first line (a title, or a before -> after)
    int measured = -1;          // -1 the tag does not say, 0 not measured, 1 measured
    double lifeS = 0.0;         // a running-out bar of this many seconds (0 = none)
    bool turned = false;        // her "you turned it to ..." note (drawn by the layer, never sent by the AI)
};

struct TagLook {
    bool card = false;        // the v37 card, else the plain text tag
    bool dashed = false;      // changed, not measured: a dashed, pale frame
    bool hollowGlyph = false; // the glyph as an outline (dashed or grey)
    bool strip = false;       // the black strip under the card
    std::string stripText;    // MEASURED, or how long ago
    bool bar = false;         // the running-out bar
    bool redNote = false;     // her note: red words, no glyph
};

/** "1 MIN AGO", "2 MIN AGO", "2 H AGO"; under a minute (a tag with an early grey of its own) "MOMENTS AGO". */
inline std::string ageWords(double ageS)
{
    if (!(ageS >= 60.0)) return "MOMENTS AGO";
    long const minutes = static_cast<long>(ageS / 60.0);
    if (minutes < 60) return std::to_string(minutes) + " MIN AGO";
    return std::to_string(minutes / 60) + " H AGO";
}

inline bool isCard(TagFaceFacts const& f)
{
    return !f.turned && (f.hasTitle || f.measured != -1 || f.lifeS > 0.0);
}

/** The look of one tag. `grey`: aged or calmed (mcp::tags::drawGrey); `ageS`: its age in seconds. */
inline TagLook tagLookOf(TagFaceFacts const& f, bool grey, double ageS)
{
    TagLook l;
    if (f.turned) {
        l.redNote = true;
        return l;
    }
    l.card = isCard(f);
    if (!l.card) return l;
    l.dashed = f.glyph == AiTag::Tweak && f.measured != 1;
    l.hollowGlyph = l.dashed || grey;
    l.strip = f.measured == 1;
    if (l.strip) l.stripText = grey ? ageWords(ageS) : "MEASURED";
    l.bar = f.lifeS > 0.0;
    return l;
}

// ------------------------------------------------------------------------------------------------------------------ size

constexpr float kCardBarW = 4.0f;    // the kind's colour down the left edge
constexpr float kCardPadX = 8.0f;
constexpr float kCardPadY = 5.0f;
constexpr float kCardLineH = 17.0f;
constexpr float kCardStripH = 14.0f;
constexpr float kCardBarH = 8.0f;
constexpr float kTitleCharPx = 7.4f; // the bold line, Inter-Bold 12.5 px
constexpr float kLineCharPx = 6.4f;  // the second line, 12 px

struct TagSize {
    float w = 0.0f, h = 0.0f;
};

/** The frame of a tag (patch px): the tag's paint, its hit test, its hover and its close cross all use it. `firstChars`: the first line (the title of a card,
 *  else the text); `secondChars`: the card's second line; `closeSlot`: room for the close cross; `maxW`: a longer line is cut by the frame. A plain tag is
 *  exactly the old frame (aiTagWidthPx + the cross, aiTagHeightPx). */
inline TagSize tagSizeOf(TagFaceFacts const& f, std::size_t firstChars, std::size_t secondChars, float closeSlot, float maxW)
{
    if (!isCard(f))
        return { std::min(maxW, aiTagWidthPx(firstChars) + closeSlot), aiTagHeightPx };
    float const lines = std::max(static_cast<float>(firstChars) * kTitleCharPx, static_cast<float>(secondChars) * kLineCharPx);
    float const w = lines + kCardBarW + aiTagGlyphSlotPx + kCardPadX + closeSlot;
    float h = 2.0f * kCardPadY + kCardLineH * (secondChars > 0 ? 2.0f : 1.0f);
    if (f.measured == 1) h += kCardStripH;
    if (f.lifeS > 0.0) h += kCardBarH;
    return { std::min(maxW, w), h };
}

// ------------------------------------------------------------------------------------------------------------------ life

constexpr double kMinLifeS = 1.0;
constexpr double kMaxLifeS = 3600.0;

/** The life of a tag from its lifeMs: negative, NaN or 0 = none; else 1 s .. 1 h. */
inline double lifeFromMs(double ms)
{
    if (!std::isfinite(ms) || ms <= 0.0) return 0.0;
    return std::clamp(ms / 1000.0, kMinLifeS, kMaxLifeS);
}

/** How much of the bar is left: 1 .. 0 (a tag from the future is full; no life: never runs out). */
inline float lifeLeft(double ageS, double lifeS)
{
    if (!(lifeS > 0.0)) return 1.0f;
    return static_cast<float>(std::clamp(1.0 - ageS / lifeS, 0.0, 1.0));
}

inline bool lifeIsOver(double ageS, double lifeS)
{
    return lifeS > 0.0 && ageS >= lifeS;
}

// ------------------------------------------------------------------------------------------------------------------ her edit

constexpr double kTurnedNoteS = 6.0; // her red note stays this long

/** "you turned it to <the word that is new>": the first word where the two texts differ (as they stand now), else the last word of the new text. */
inline std::string turnedWords(std::string_view before, std::string_view after)
{
    auto const split = [](std::string_view s) {
        std::vector<std::string> out;
        std::string cur;
        for (char c : s) {
            if (c == ' ') {
                if (!cur.empty()) out.push_back(std::move(cur));
                cur.clear();
            } else {
                cur += c;
            }
        }
        if (!cur.empty()) out.push_back(std::move(cur));
        return out;
    };
    auto const b = split(before);
    auto const a = split(after);
    if (a.empty()) return "you turned it to nothing";
    std::size_t at = a.size() - 1;
    for (std::size_t i = 0; i < std::min(a.size(), b.size()); ++i)
        if (a[i] != b[i]) {
            at = i;
            break;
        }
    return "you turned it to " + detail::cutUtf8(a[at], kTokenMaxBytes);
}

enum class WatchVerdict { Same, AiChanged, HerEdit };

/** The box's text now against what the tag saw. `aiAfterTexts`: the texts the AI's own changes since the tag left the box in (its marks). No snapshot:
 *  nothing is compared (never a verdict against her). */
inline WatchVerdict watchVerdict(std::string const& snapshot, std::string const& current, std::vector<std::string> const& aiAfterTexts)
{
    if (snapshot.empty() || current == snapshot) return WatchVerdict::Same;
    for (auto const& t : aiAfterTexts)
        if (t == current) return WatchVerdict::AiChanged;
    return WatchVerdict::HerEdit;
}

// ------------------------------------------------------------------------------------------------------------------ when

constexpr double kBarFrameS = 0.2;   // a running-out bar repaints five times a second
constexpr double kWatchPollS = 0.5;  // a watched box is looked at twice a second

struct FaceTimes {
    double madeAt = 0.0;
    double greyAfter = tags::kDefaultGreyAfterS; // 0 = never grey
    bool artist = false;
    int measured = -1;
    double lifeS = 0.0;
    bool watched = false;
};

/** The next moment (s) after `now` when a tag changes its face or a watched box is looked at again, or nothing (no timer is needed). An item whose
 *  life is over is due now (the timer prunes it). Her own notes never have one. */
template <typename Items, typename Facts>
std::optional<double> nextFaceEventAt(Items const& items, double now, Facts&& facts)
{
    std::optional<double> next;
    auto const consider = [&next](double at) {
        if (!next || at < *next) next = at;
    };
    for (auto const& item : items) {
        FaceTimes const f = facts(item);
        if (f.artist) continue;
        double const age = now - f.madeAt;
        if (f.greyAfter > 0.0) {
            if (age < f.greyAfter)
                consider(f.madeAt + f.greyAfter);
            else if (f.measured == 1)
                consider(f.madeAt + (std::floor(age / 60.0) + 1.0) * 60.0); // its strip reads a new minute
        }
        if (f.lifeS > 0.0)
            consider(lifeIsOver(age, f.lifeS) ? now : std::min(f.madeAt + f.lifeS, now + kBarFrameS));
        if (f.watched) consider(now + kWatchPollS);
    }
    return next;
}

/** Did any tag's FACE change between two moments (s)? A tag turned grey, its strip read a new minute, its bar ran (a bar moves all the time) or its life
 *  ended. The poll of a watched box alone is no change: the timer repaints the canvas only when this is true (or the list itself changed). */
template <typename Items, typename Facts>
bool faceChangedBetween(Items const& items, double from, double to, Facts&& facts)
{
    for (auto const& item : items) {
        FaceTimes const f = facts(item);
        if (f.artist) continue;
        if (f.lifeS > 0.0) return true; // running (it moves) or over (it goes)
        if (f.greyAfter <= 0.0) continue;
        double const greyAt = f.madeAt + f.greyAfter;
        if (greyAt > from && greyAt <= to) return true;
        if (f.measured == 1 && to >= greyAt && std::floor((to - f.madeAt) / 60.0) != std::floor((from - f.madeAt) / 60.0)) return true;
    }
    return false;
}

} // namespace mcp::tagface
