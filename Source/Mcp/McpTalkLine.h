/*
 // Copyright (c) 2026 PlugData MCP Team
 // For information on usage and redistribution, and for a DISCLAIMER OF ALL
 // WARRANTIES, see the file, "LICENSE.txt," in this distribution.
*/
#pragma once

// Fork night A (2026-11-29): the pill as a TALK LINE, and what Alphi shows after his answer on Pd objects. JUCE-free and Pd-free
// (Tests/mcp/talk_line_test.cpp through scripts/test-bridge-safety.sh). Pictures: mcp-server docs/research/ai-midi-face-v5/v59, v60,
// v61 and refs/pill-after-answer-wish-2026-11-29.png; style: docs/design/alphi-style.md.
//
//  - AnswerMarks: what the ENGINE did for the AI (C++ is the truth): a box the AI's batch retyped or relabelled (its text before and
//    after) and a box the AI's batch created. Written by the bridge where the change happens (MCPBridgeCmdBatchPd.cpp,
//    MCPBridgeCmdObjects.cpp), under the Pd lock on the message or bridge thread; read by the canvas on the message thread. A small
//    mutex, bounded (kAnswerMarksMax), pointers compared only, never dereferenced here.
//  - answerRows: the lines of the blue bubble. A line wears a tick ONLY when the server's word for that turn (the `/chat/msg` third
//    argument, services/talk-mark.ts, parsed by McpCopilotTalk.h parseTalkWork) proves it: `changed` ticks the engine's change rows,
//    `measured=<dB>` above kAudibleDb ticks "measured: audible", `explained` ticks "explained on the canvas". Without the word the rows
//    are said plainly, without a tick. A measured silence is said without a tick (a silence is a fact, not a success).
//  - talkLineLayout / selectionChipLabel: the floating pill drawn as the talk line: + | subject chip | words | quick/deep | Enter.
//  - boxHasOwnTalkLine / selectionPillGivesWayToWidgetLine: one line, never two: an ai.* widget that draws its own talk line (the widget family's
//    kit) keeps the floating pill closed on a plain selection; its subject chip, where a pill does show, is the widget's name.
//  - afterAnswerGeometry / answerKeyAt: where the head, the bubble and the yellow tab (keep / no / another / words) go, and what a
//    click on the tab is.
//  - placeAfterAnswer (2026-12-03, owner live: his view lay ON TOP of two canvas tags): the view goes BESIDE the subject, its tags and
//    every other AI overlay (regions, ghosts, notes) and every box: right of the whole cluster, else below, else left, else past the
//    right edge of what was in the way. The canvas hands it the rectangles; it never covers one (tested with a scatter of scenes).
//  - firstWords / wrapWords / answerKeysShown: the bubble reads (13.5 px, wrapped at words, an explanation says the answer's first
//    words with the honest tick), and a pure explanation has no keep / no / another / words row (nothing to keep).

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <climits>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "McpCopilotTalk.h"

namespace mcp {

// -------------------------------------------------------------------------------------------------------- the engine's record

// The one clock of the marks, the prompt and the proof: steady (a wall-clock step never drops or misattributes a mark).
inline std::int64_t answerNowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

enum class AnswerMarkKind { Changed, New };

struct AnswerMark {
    void const* canvas = nullptr; // compared only
    void const* box = nullptr;    // compared only (the box as it is now: a retype recreates it)
    AnswerMarkKind kind = AnswerMarkKind::Changed;
    std::string before; // Changed: the box's text before the AI's first change in the window
    std::string after;  // the box's text after the AI's last change
    std::int64_t ms = 0;
};

constexpr std::size_t kAnswerMarksMax = 64;
constexpr std::size_t kAnswerMarkChars = 60;

namespace talkline_detail {

// One plain line: control characters become a blank, runs of blanks collapse, cut at `limit` bytes on a UTF-8 boundary.
inline std::string oneLine(std::string_view s, std::size_t limit = kAnswerMarkChars)
{
    std::string out;
    out.reserve(std::min(s.size(), limit));
    bool blank = false;
    for (char ch : s) {
        auto const c = static_cast<unsigned char>(ch);
        if (c < 0x20 || c == 0x7f || c == ' ') {
            blank = !out.empty();
            continue;
        }
        if (blank) {
            if (out.size() + 1 >= limit) break;
            out.push_back(' ');
            blank = false;
        }
        if (out.size() >= limit) break;
        out.push_back(ch);
    }
    // never end inside a UTF-8 sequence
    std::size_t end = out.size();
    std::size_t i = end;
    while (i > 0 && (static_cast<unsigned char>(out[i - 1]) & 0xC0) == 0x80) --i;
    if (i > 0) {
        auto const lead = static_cast<unsigned char>(out[i - 1]);
        std::size_t const need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
        if (end - (i - 1) < need) out.resize(i - 1);
    }
    return out;
}

// The UTF-8 sequence length a lead byte announces (a stray continuation byte counts as one).
inline std::size_t utf8Len(unsigned char lead)
{
    return lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
}

// The byte offset after the first `n` code points of `s` (all of it when it has fewer).
inline std::size_t bytesOfFirst(std::string_view s, std::size_t n)
{
    std::size_t i = 0;
    for (std::size_t k = 0; k < n && i < s.size(); ++k) i += std::min(utf8Len(static_cast<unsigned char>(s[i])), s.size() - i);
    return i;
}

inline std::size_t codePoints(std::string_view s)
{
    std::size_t n = 0;
    for (char c : s)
        if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) ++n;
    return n;
}

} // namespace talkline_detail

constexpr std::size_t kExplainedChars = 60;       // an explanation's first words in the bubble
constexpr char const* kEllipsis = "\xE2\x80\xA6"; // U+2026

// The first ~`maxChars` code points of an answer for the bubble: one line, whole when it fits, else cut where a word ends (never in the
// middle of one, no trailing comma or colon) and closed with the ellipsis; a single word longer than the limit is cut at the limit.
inline std::string firstWords(std::string_view text, std::size_t maxChars = kExplainedChars)
{
    auto const line = talkline_detail::oneLine(text, text.size() + 1);
    if (talkline_detail::codePoints(line) <= maxChars) return line;
    auto const cut = talkline_detail::bytesOfFirst(line, maxChars);
    std::size_t end = cut;
    if (line[cut] != ' ') { // the limit falls inside a word: back to the blank before it (a lone long word keeps the hard cut)
        auto const blank = line.rfind(' ', cut);
        if (blank != std::string::npos && blank > 0) end = blank;
    }
    while (end > 0 && (line[end - 1] == ' ' || line[end - 1] == ',' || line[end - 1] == ';' || line[end - 1] == ':' || line[end - 1] == '-')) --end;
    return line.substr(0, end) + kEllipsis;
}

// `text` wrapped at blanks into lines no wider than `maxW` (`widthOf(std::string)` measures one); a word wider than a line is split by
// code points; more than `maxLines` lines: the last one is cut to fit with the ellipsis. Empty text: no lines.
template <typename Measure>
std::vector<std::string> wrapWords(std::string_view text, float maxW, std::size_t maxLines, Measure&& widthOf)
{
    std::vector<std::string> words;
    for (std::size_t i = 0; i < text.size();) {
        while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == '\n' || text[i] == '\r')) ++i;
        std::size_t const st = i;
        while (i < text.size() && !(text[i] == ' ' || text[i] == '\t' || text[i] == '\n' || text[i] == '\r')) ++i;
        if (i > st) words.emplace_back(text.substr(st, i - st));
    }
    std::vector<std::string> lines;
    std::string cur;
    for (auto const& word : words) {
        std::string w = word;
        while (!w.empty()) {
            auto const trial = cur.empty() ? w : cur + " " + w;
            if (widthOf(trial) <= maxW) {
                cur = trial;
                break;
            }
            if (!cur.empty()) { // the line is full: the word starts the next one
                lines.push_back(cur);
                cur.clear();
                continue;
            }
            std::size_t n = talkline_detail::codePoints(w); // alone and still too wide: the longest start that fits (at least one code point)
            while (n > 1 && widthOf(w.substr(0, talkline_detail::bytesOfFirst(w, n))) > maxW) --n;
            std::size_t take = talkline_detail::bytesOfFirst(w, n);
            if (take == 0) take = 1; // invalid UTF-8 (no code point counted): still move on, never loop forever
            lines.push_back(w.substr(0, take));
            w.erase(0, take);
        }
    }
    if (!cur.empty()) lines.push_back(cur);
    if (maxLines > 0 && lines.size() > maxLines) {
        lines.resize(maxLines);
        auto& last = lines.back();
        while (!last.empty() && widthOf(last + kEllipsis) > maxW) {
            auto const blank = last.rfind(' ');
            if (blank != std::string::npos && blank > 0) last.resize(blank);
            else {
                auto const cps = talkline_detail::codePoints(last);
                auto const keep = cps > 1 ? talkline_detail::bytesOfFirst(last, cps - 1) : std::size_t { 0 };
                last.resize(keep < last.size() ? keep : last.size() - 1); // always shorter: never loop forever
            }
        }
        last += kEllipsis;
    }
    return lines;
}

class AnswerMarks {
public:
    // The AI's batch created `box` with this text.
    void noteNew(void const* canvas, void const* box, std::string_view text, std::int64_t ms)
    {
        if (!canvas || !box) return;
        std::lock_guard<std::mutex> lock(m_);
        dropBox(box);
        push({ canvas, box, AnswerMarkKind::New, {}, talkline_detail::oneLine(text), ms });
    }

    // The AI changed the text of `oldBox` (a retype recreates it as `newBox`; a relabel keeps it: newBox == oldBox). A box already in
    // the record keeps its first `before` (and stays New when the AI made it): the bubble says the whole change of the answer.
    void noteChanged(void const* canvas, void const* oldBox, void const* newBox, std::string_view before, std::string_view after, std::int64_t ms)
    {
        if (!canvas || !oldBox || !newBox) return;
        std::lock_guard<std::mutex> lock(m_);
        if (newBox != oldBox) dropBox(newBox); // a reused address never wears two marks
        for (auto it = marks_.begin(); it != marks_.end(); ++it) {
            if (it->box == oldBox && it->canvas == canvas) {
                it->box = newBox;
                it->after = talkline_detail::oneLine(after);
                it->ms = ms;
                if (it->kind == AnswerMarkKind::Changed && it->before == it->after) marks_.erase(it); // changed back: nothing to say
                return;
            }
        }
        auto const b = talkline_detail::oneLine(before);
        auto const a = talkline_detail::oneLine(after);
        if (b == a) return; // nothing changed on the box's face
        push({ canvas, newBox, AnswerMarkKind::Changed, b, a, ms });
    }

    // A new answer starts on `canvas` (the artist sent a prompt from its pill): what the AI did before is not this answer's (a box he
    // made earlier and changes now is "changed", not "new").
    void startAnswer(void const* canvas)
    {
        std::lock_guard<std::mutex> lock(m_);
        marks_.erase(std::remove_if(marks_.begin(), marks_.end(), [canvas](AnswerMark const& e) { return e.canvas == canvas; }), marks_.end());
    }

    // The box is gone (deleted by the AI): its mark goes too.
    void forgetBox(void const* box)
    {
        std::lock_guard<std::mutex> lock(m_);
        dropBox(box);
    }

    // The marks of `canvas` made at or after `sinceMs`, oldest first (a copy).
    std::vector<AnswerMark> since(void const* canvas, std::int64_t sinceMs) const
    {
        std::lock_guard<std::mutex> lock(m_);
        std::vector<AnswerMark> out;
        for (auto const& e : marks_)
            if (e.canvas == canvas && e.ms >= sinceMs) out.push_back(e);
        return out;
    }

    std::size_t size() const
    {
        std::lock_guard<std::mutex> lock(m_);
        return marks_.size();
    }

private:
    void dropBox(void const* box)
    {
        marks_.erase(std::remove_if(marks_.begin(), marks_.end(), [box](AnswerMark const& e) { return e.box == box; }), marks_.end());
    }
    void push(AnswerMark m)
    {
        if (marks_.size() >= kAnswerMarksMax) marks_.erase(marks_.begin());
        marks_.push_back(std::move(m));
    }

    mutable std::mutex m_;
    std::vector<AnswerMark> marks_;
};

// -------------------------------------------------------------------------------------------------------- the bubble's lines

constexpr double kAudibleDb = -60.0; // a reading above this is audible (CLAUDE.md "audible means a MEASURED peak above -60 dBFS")
constexpr std::size_t kBubbleRowsMax = 5;

struct BubbleRow {
    std::string text;
    bool tick = false;
};

// "lop~ 2400" -> "lop~ 900" says "lop~ 2400 → 900": the words the two share at the start are said once.
inline std::string changeText(std::string const& before, std::string const& after)
{
    auto words = [](std::string const& s) {
        std::vector<std::string> w;
        std::size_t i = 0;
        while (i < s.size()) {
            while (i < s.size() && s[i] == ' ') ++i;
            std::size_t const st = i;
            while (i < s.size() && s[i] != ' ') ++i;
            if (i > st) w.push_back(s.substr(st, i - st));
        }
        return w;
    };
    auto const a = words(after);
    auto const b = words(before);
    std::size_t same = 0;
    while (same < a.size() && same < b.size() && a[same] == b[same] && same + 1 < a.size()) ++same;
    std::string tail;
    for (std::size_t i = same; i < a.size(); ++i) tail += (tail.empty() ? "" : " ") + a[i];
    return before + " \xE2\x86\x92 " + tail; // U+2192
}

// What the canvas strikes through beside a changed box ("2400" was): the words of `before` after the ones it shares with `after`;
// the whole `before` when they share none.
inline std::string beforeTail(std::string const& before, std::string const& after)
{
    std::size_t i = 0;
    std::size_t lastBreak = 0;
    while (i < before.size() && i < after.size() && before[i] == after[i]) {
        ++i;
        if (before[i - 1] == ' ') lastBreak = i;
    }
    if (i == before.size() && i == after.size()) return before;
    auto tail = before.substr(lastBreak);
    return tail.empty() ? before : tail;
}

// `provenMs`: when the server's word arrived; a change row is ticked only for a mark made at or before it (a later change of the
// AI's was not part of what that word proved). Default: every mark (the word came after all of them).
//
// `sentence`: the AI line that carried the server's word (the pill line of the turn). An explanation says its first words (with the same
// honest tick, the word proved it) instead of the bare receipt; without one the row is the receipt.
inline std::vector<BubbleRow> answerRows(std::vector<AnswerMark> const& marks, TalkWork const& work, std::int64_t provenMs = INT64_MAX,
    std::string_view sentence = {})
{
    std::vector<BubbleRow> rows;
    bool const proved = work.kind == TalkWorkKind::Changed;
    std::size_t const room = kBubbleRowsMax - (work.hasDb ? 1 : 0) - (work.kind == TalkWorkKind::Explained ? 1 : 0);
    std::size_t shown = 0;
    for (auto const& m : marks) {
        if (shown + 1 >= room && marks.size() > room) break; // keep one row for "+ n more"
        rows.push_back({ m.kind == AnswerMarkKind::New ? "new: " + m.after : changeText(m.before, m.after), proved && m.ms <= provenMs });
        ++shown;
    }
    if (shown < marks.size())
        rows.push_back({ "+ " + std::to_string(marks.size() - shown) + " more", false });
    if (marks.empty() && proved)
        rows.push_back({ work.changes > 0 ? "changed " + std::to_string(work.changes) + (work.changes == 1 ? " thing" : " things") : std::string("changed it"), true });
    if (work.kind == TalkWorkKind::Explained) {
        auto const words = firstWords(sentence);
        rows.push_back({ words.empty() ? std::string("explained on the canvas") : words, true });
    }
    if (work.hasDb) {
        if (work.db > kAudibleDb)
            rows.push_back({ "measured: audible " + std::to_string(static_cast<int>(work.db >= 0 ? work.db + 0.5 : work.db - 0.5)) + " dB", true });
        else
            rows.push_back({ "measured: silent", false });
    }
    return rows;
}

// The keep / no / another / words row is for something to keep: a change, an idea (a new box), or a turn nothing is known about. A pure
// explanation (the server proved only `explained`, and the engine changed no box) has nothing to keep: the tick in the bubble is enough.
inline bool answerKeysShown(TalkWork const& work, std::size_t markCount)
{
    return !(work.kind == TalkWorkKind::Explained && markCount == 0);
}

// -------------------------------------------------------------------------------------------------------- the talk line (the pill)

constexpr float kTalkPlusCx = 15.0f;     // the + disc's centre, from the pill's left
constexpr float kTalkPlusR = 8.0f;
constexpr float kTalkChipX = 29.0f;      // the subject chip starts here
constexpr float kTalkChipPadX = 9.0f;    // its text inset, each side
constexpr float kTalkChipH = 19.0f;
constexpr float kTalkGap = 7.0f;
constexpr float kTalkEnterW = 50.0f;     // the Enter keycap
constexpr float kTalkRightPad = 5.0f;
constexpr float kTalkTextPx = 13.0f;     // the line's words, semi-bold: readable at 100 % (owner)
constexpr float kTalkChipTextPx = 11.5f; // the chip's label, bold
constexpr std::size_t kTalkChipChars = 20;

struct TalkLineLayout {
    float chipX = 0, chipW = 0; // chipW 0: no chip
    float spellX = 0, spellW = 0; // the toy box's spell chip after it (McpToyBox.h); spellW 0: none. A click on it takes it out
    float textX = 0;            // the words (the field, or Alphi's sentence) start here
    float textRight = 0;        // ... and end here (before the lane chip)
    float laneX = 0;            // the quick / deep chip
    float enterX = 0;           // the Enter keycap
    bool hasLane = true, hasEnter = true; // a narrow dock drops them
};

// `w`: the pill's width; `chipTextW`: the subject label's measured width (0 = no chip); `laneW`: the quick / deep chip's width.
constexpr float kTalkLaneMinW = 260.0f;  // narrower: no quick / deep chip
constexpr float kTalkEnterMinW = 160.0f; // narrower: no Enter keycap (Enter on the keyboard still sends)
constexpr float kTalkSpellMark = 9.0f;   // the spell chip: Alphi's blue square, its name, a small x
constexpr float kTalkSpellXW = 9.0f;

// `spellTextW`: the spell card's name, measured (0 = no spell chip): the chip sits right after the subject chip, at most a third of the line.
inline TalkLineLayout talkLineLayout(float w, float chipTextW, float laneW, float spellTextW = 0.0f)
{
    TalkLineLayout l;
    l.hasEnter = w >= kTalkEnterMinW;
    l.hasLane = w >= kTalkLaneMinW;
    l.chipX = kTalkChipX;
    l.chipW = chipTextW > 0.0f ? chipTextW + 2.0f * kTalkChipPadX : 0.0f;
    float const maxChip = std::max(0.0f, w * 0.45f);
    if (l.chipW > maxChip) l.chipW = maxChip; // a long subject never eats the line
    l.textX = l.chipW > 0.0f ? l.chipX + l.chipW + kTalkGap : kTalkChipX;
    if (spellTextW > 0.0f) {
        l.spellX = l.textX;
        l.spellW = std::min(std::max(0.0f, w / 3.0f), kTalkChipPadX + kTalkSpellMark + 4.0f + spellTextW + 4.0f + kTalkSpellXW + kTalkChipPadX);
        l.textX = l.spellX + l.spellW + kTalkGap;
    }
    l.enterX = l.hasEnter ? w - kTalkRightPad - kTalkEnterW : w;
    l.laneX = l.hasLane ? l.enterX - kTalkGap - laneW : l.enterX;
    float const right = l.hasLane || l.hasEnter ? l.laneX - kTalkGap : w - kTalkRightPad;
    if (l.spellW > 0.0f) { // the words keep at least 24 px: the spell chip gives way (down to its mark and its x)
        float const minSpell = kTalkChipPadX + kTalkSpellMark + 4.0f + kTalkSpellXW + kTalkChipPadX;
        float const fit = right - 24.0f - kTalkGap - l.spellX;
        if (l.spellW > fit) {
            l.spellW = std::max(minSpell, fit);
            l.textX = l.spellX + l.spellW + kTalkGap;
        }
    }
    l.textRight = std::max(l.textX, std::min(w - kTalkRightPad, std::max(l.textX + 24.0f, right))); // never past the pill's edge
    return l;
}

// One line (2026-12-03, owner: the widget's own talk line IS the pill). An ai.* pd-lua widget that draws its own talk line (the conversation
// kit and the talk block of the widget family) is the artist's one input: the floating selection pill gives way to it, so two lines are never
// open on one widget. The fork reads this from the box (its class), no widget has to announce anything.
//
// The widget's name from a box's text (its first word): `ai.midi5 m5 12 110 0 ...` -> "ai.midi5"; the legacy `ai-midi5` and the pd-lua shadow
// class `ai.midi5:gfx` read the same way. "" when the box is not an ai.<word> object.
inline std::string aiWidgetNameOfBoxText(std::string_view text)
{
    std::size_t b = 0;
    while (b < text.size() && (text[b] == ' ' || text[b] == '\t' || text[b] == '\n' || text[b] == '\r')) ++b;
    std::size_t e = b;
    while (e < text.size() && text[e] != ' ' && text[e] != '\t' && text[e] != '\n' && text[e] != '\r') ++e;
    std::string word(text.substr(b, e - b));
    constexpr std::string_view gfx = ":gfx";
    if (word.size() > gfx.size() && word.compare(word.size() - gfx.size(), gfx.size(), gfx) == 0) word.resize(word.size() - gfx.size());
    if (word.compare(0, 3, "ai-") == 0) word[2] = '.';
    if (word.size() < 4 || word.size() > 32 || word.compare(0, 3, "ai.") != 0) return {};
    if (word[3] < 'a' || word[3] > 'z') return {};
    for (std::size_t i = 4; i < word.size(); ++i) {
        char const c = word[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return {};
    }
    return word;
}

// The widgets that carry their own talk line she can TYPE into (they ask for focus: block ai-kit, ai.midi5's v61 strip, ai.draw's kit).
// The rest keep the selection pill: the looper, the kitchen's pot, the classic ai.midi, the camera, the image, and the widgets whose line only
// shows Alphi's sentence and cannot ask (ai.ear, ai.jobs, ai.sense8; review 2026-12-03: hiding the pill there left her no way to ask).
inline bool widgetHasOwnTalkLine(std::string_view widget)
{
    for (std::string_view const w : { "ai.midi5", "ai.draw", "ai.tap", "ai.knob", "ai.dice", "ai.seq", "ai.grid", "ai.paint", "ai.sketch", "ai.strip",
             "ai.listen" })
        if (widget == w) return true;
    return false;
}

inline bool boxHasOwnTalkLine(std::string_view boxText)
{
    return widgetHasOwnTalkLine(aiWidgetNameOfBoxText(boxText));
}

// Does the floating selection pill give way to the widget's own line? Yes for exactly ONE selected box that has its own line, unless that
// widget asked for the pill itself (its pencil / request: the focus word, the docked pill), a toy-box card waits in the pill, or Play is on.
inline bool selectionPillGivesWayToWidgetLine(std::size_t selectedCount, bool singleBoxHasOwnLine, bool widgetAskedForFocus, bool cardWaiting, bool playSelect)
{
    return selectedCount == 1 && singleBoxHasOwnLine && !widgetAskedForFocus && !cardWaiting && !playSelect;
}

// The subject chip: one box = its text, cut (an ai.* widget: its name, never its creation arguments); more = "n boxes". Ends in ":" like the
// widget's "9 notes:".
inline std::string selectionChipLabel(std::size_t count, std::string_view firstText)
{
    if (count == 0) return {};
    if (count > 1) return std::to_string(count) + " boxes:";
    if (auto widget = aiWidgetNameOfBoxText(firstText); !widget.empty()) return widget + ":";
    auto t = talkline_detail::oneLine(firstText, kTalkChipChars);
    if (t.empty()) return "this:";
    if (firstText.size() > t.size()) t += "...";
    return t + ":";
}

// -------------------------------------------------------------------------------------------------------- after the answer

struct TalkRect {
    float x = 0, y = 0, w = 0, h = 0;
    float right() const { return x + w; }
    float bottom() const { return y + h; }
    bool contains(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
    // Share area (touching edges do not count; an empty rectangle shares none).
    bool intersects(TalkRect const& o) const { return w > 0 && h > 0 && o.w > 0 && o.h > 0 && x < o.right() && o.x < right() && y < o.bottom() && o.y < bottom(); }
};

constexpr float kHeadW = 56.0f, kHeadH = 36.0f; // alphi-style.md 6 (the widget's head)
constexpr float kHeadGap = 36.0f;               // between the selection and his head
// The bubble reads at 100 % (owner 2026-12-03: "hard to read"): 13.5 px type, a line is kBubbleRowH high, a row may wrap.
constexpr float kBubbleTextPx = 13.5f;
constexpr float kBubbleRowH = 21.0f, kBubblePadY = 9.0f, kBubblePadX = 14.0f, kBubbleTail = 8.0f;
constexpr float kBubbleTextMaxW = 264.0f;       // a line of the bubble wraps at this width (canvas px at zoom 1)
constexpr std::size_t kBubbleLinesPerRow = 2;   // a row wraps to at most this many lines (the rest is the ellipsis)
constexpr float kBubbleTickRoom = 26.0f;        // the tick disc's column at the bubble's right
constexpr float kTabKey = 26.0f, kTabGap = 2.0f, kTabPad = 4.0f;
constexpr int kTabKeys = 4;
constexpr float kBubbleHeadInset = 4.0f;        // the bubble starts this far left of the head (rightwards) or ends this far right of it (leftwards)
constexpr float kFootprintPad = 6.0f;           // air around everything he draws
constexpr float kPlaceGap = 8.0f;               // the padded footprint stays this far from the cluster it stands beside
constexpr float kClusterReach = 20.0f;          // an overlay this near the subject (a tag's leader is at most 14 px) belongs to its cluster

// Which way the view stands from the subject: beside it (right), under it, left of it, or past the right edge of what was in the way.
enum class AnswerSide { Right, Below, Left, Edge };

struct AfterAnswerGeo {
    TalkRect head, bubble, tab; // tab: empty (0 x 0) when there are no keys
    AnswerSide side = AnswerSide::Right;
};

// The group with the head at (headX, headY): the bubble above it (`lines` lines of text), the tab under it (no tab: an empty rect).
// `bubbleLeft`: the bubble runs left of the head (the view stands left of the subject), else it runs right of it.
inline AfterAnswerGeo afterAnswerGeometryAt(float headX, float headY, float bubbleW, std::size_t lines, bool withTab, bool bubbleLeft)
{
    AfterAnswerGeo g;
    g.head = { headX, headY, kHeadW, kHeadH };
    float const bh = static_cast<float>(std::max<std::size_t>(lines, 1)) * kBubbleRowH + 2.0f * kBubblePadY;
    float const cx = g.head.x + kHeadW * 0.5f;
    float const bx = bubbleLeft ? g.head.right() + kBubbleHeadInset - bubbleW : g.head.x - kBubbleHeadInset;
    g.bubble = { bx, g.head.y - kBubbleTail - bh - 6.0f, bubbleW, bh };
    if (withTab) {
        float const tw = kTabKeys * kTabKey + (kTabKeys - 1) * kTabGap + 2.0f * kTabPad;
        g.tab = { cx - tw * 0.5f, g.head.y + kHeadH + 10.0f, tw, kTabKey + 2.0f * kTabPad };
    }
    return g;
}

// `anchor`: the selection the artist asked about (canvas px); `bubbleW`: the bubble's measured width; `lines`: its lines of text.
inline AfterAnswerGeo afterAnswerGeometry(TalkRect anchor, float bubbleW, std::size_t lines, bool withTab = true, bool bubbleLeft = false)
{
    return afterAnswerGeometryAt(anchor.x + anchor.w + kHeadGap, anchor.y + std::max(0.0f, (anchor.h - kHeadH) * 0.5f), bubbleW, lines, withTab,
        bubbleLeft);
}

// Everything the view draws: the bubble with its tail, the head with its antenna and the block under it, the tab; padded by kFootprintPad.
inline TalkRect afterAnswerFootprint(AfterAnswerGeo const& g)
{
    float x0 = std::min(g.bubble.x, g.head.x), x1 = std::max(g.bubble.right(), g.head.right());
    float const y0 = std::min(g.bubble.y, g.head.y - 12.0f);
    float y1 = g.head.bottom() + 3.0f;
    if (g.tab.w > 0.0f && g.tab.h > 0.0f) {
        x0 = std::min(x0, g.tab.x);
        x1 = std::max(x1, g.tab.right());
        y1 = std::max(y1, g.tab.bottom());
    }
    return { x0 - kFootprintPad, y0 - kFootprintPad, x1 - x0 + 2.0f * kFootprintPad, y1 - y0 + 2.0f * kFootprintPad };
}

namespace talkline_detail {

inline AfterAnswerGeo moved(AfterAnswerGeo g, float dx, float dy)
{
    for (auto* r : { &g.head, &g.bubble, &g.tab }) {
        r->x += dx;
        r->y += dy;
    }
    return g;
}

inline TalkRect unite(TalkRect a, TalkRect b)
{
    float const x0 = std::min(a.x, b.x), y0 = std::min(a.y, b.y);
    return { x0, y0, std::max(a.right(), b.right()) - x0, std::max(a.bottom(), b.bottom()) - y0 };
}

} // namespace talkline_detail

// Where his view goes (2026-12-03, owner live: it lay on top of two canvas tags). `subject`: the boxes she asked about (and the marks'
// words beside them); `overlays`: every rectangle the AI drew on the canvas (tags, regions, ghosts, notes); `boxes`: her objects. The
// overlays that touch the subject (a tag stands 14 px from its boxes, stacked ones touch each other) are its cluster, and the view stands
// beside the WHOLE cluster, never on any rectangle: right of it, else below, else left; when none of those is free, stepping right past
// whatever is in the way, and at last right of everything (the edge). The last one cannot meet anything, so the answer never covers.
inline AfterAnswerGeo placeAfterAnswer(TalkRect subject, std::vector<TalkRect> const& overlays, std::vector<TalkRect> const& boxes, float bubbleW,
    std::size_t lines, bool withTab)
{
    using talkline_detail::moved;
    using talkline_detail::unite;
    TalkRect cluster = subject;
    std::vector<bool> taken(overlays.size(), false);
    for (bool grew = true; grew;) {
        grew = false;
        TalkRect const reach { cluster.x - kClusterReach, cluster.y - kClusterReach, cluster.w + 2.0f * kClusterReach, cluster.h + 2.0f * kClusterReach };
        for (std::size_t i = 0; i < overlays.size(); ++i)
            if (!taken[i] && reach.intersects(overlays[i])) {
                cluster = unite(cluster, overlays[i]);
                taken[i] = true;
                grew = true;
            }
    }
    std::vector<TalkRect> obstacles(overlays);
    obstacles.insert(obstacles.end(), boxes.begin(), boxes.end());
    obstacles.push_back(subject);
    auto const blocker = [&obstacles](AfterAnswerGeo const& g, TalkRect& out) {
        auto const fp = afterAnswerFootprint(g);
        bool hit = false;
        for (auto const& o : obstacles)
            if (fp.intersects(o)) {
                out = hit ? unite(out, o) : o;
                hit = true;
            }
        return hit;
    };
    auto const finish = [](AfterAnswerGeo g, AnswerSide side) {
        g.side = side;
        return g;
    };
    TalkRect scratch;

    // right of the whole cluster: the head's usual place from the cluster's right edge, the padded footprint kPlaceGap clear of it
    TalkRect const reachRight { subject.x, subject.y, cluster.right() - subject.x, subject.h };
    auto right = afterAnswerGeometry(reachRight, bubbleW, lines, withTab, false);
    right = moved(right, std::max(0.0f, cluster.right() + kPlaceGap - afterAnswerFootprint(right).x), 0.0f);
    if (!blocker(right, scratch)) return finish(right, AnswerSide::Right);

    // below the cluster, its left edge under the subject's
    {
        auto g = afterAnswerGeometryAt(subject.x + kBubbleHeadInset, 0.0f, bubbleW, lines, withTab, false);
        auto const fp = afterAnswerFootprint(g);
        g = moved(g, 0.0f, cluster.bottom() + kPlaceGap - fp.y);
        if (!blocker(g, scratch)) return finish(g, AnswerSide::Below);
    }

    // left of the cluster, the bubble running left of the head, level with the subject
    {
        auto g = afterAnswerGeometryAt(cluster.x - kHeadGap - kHeadW, subject.y + std::max(0.0f, (subject.h - kHeadH) * 0.5f), bubbleW, lines, withTab, true);
        auto const fp = afterAnswerFootprint(g);
        g = moved(g, std::min(0.0f, cluster.x - kPlaceGap - fp.right()), 0.0f);
        if (!blocker(g, scratch)) return finish(g, AnswerSide::Left);
    }

    // past what is in the way, to the right (a few steps), then right of everything there is
    auto stepped = right;
    for (int tries = 0; tries < 8; ++tries) {
        TalkRect in;
        if (!blocker(stepped, in)) return finish(stepped, AnswerSide::Edge);
        stepped = moved(stepped, in.right() + 2.0f - afterAnswerFootprint(stepped).x, 0.0f);
    }
    float edge = cluster.right();
    for (auto const& o : obstacles)
        edge = std::max(edge, o.right());
    return finish(moved(right, std::max(0.0f, edge + 2.0f - afterAnswerFootprint(right).x), 0.0f), AnswerSide::Edge);
}

enum class AnswerKey { None, Keep, No, Another, Words };

inline TalkRect answerKeyRect(TalkRect tab, int index)
{
    return { tab.x + kTabPad + static_cast<float>(index) * (kTabKey + kTabGap), tab.y + kTabPad, kTabKey, kTabKey };
}

inline AnswerKey answerKeyAt(TalkRect tab, float px, float py)
{
    if (tab.w <= 0.0f || tab.h <= 0.0f) return AnswerKey::None; // no tab drawn (a pure explanation): nothing is a key
    for (int i = 0; i < kTabKeys; ++i)
        if (answerKeyRect(tab, i).contains(px, py)) return static_cast<AnswerKey>(i + 1);
    return AnswerKey::None;
}

// The prompts the tab sends for "no" and "another" (the AI does the work; nothing is undone behind its back).
inline char const* answerKeyPrompt(AnswerKey k)
{
    switch (k) {
    case AnswerKey::No: return "no: take back what you just did here";
    case AnswerKey::Another: return "another version of that, please";
    default: return nullptr;
    }
}

// The after-answer view is live (drawn, clickable, and the reason the old answer line stays quiet) only while it is shown, not too old,
// and its last paint really drew it. Anything else: nothing is clickable where it was.
constexpr std::int64_t kAnswerWaitMsDecl = 10 * 60 * 1000;
inline bool afterAnswerLive(bool shown, std::int64_t sentMs, std::int64_t nowMs, bool drawnSomething)
{
    return shown && drawnSomething && nowMs - sentMs <= kAnswerWaitMsDecl;
}

// How long Alphi waits for an answer to a prompt sent from the pill, and how long the after-answer view stays without a key.
constexpr std::int64_t kAnswerWaitMs = kAnswerWaitMsDecl;

} // namespace mcp
