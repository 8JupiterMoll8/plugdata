/*
 // Copyright (c) 2026 PlugData MCP Team
 // For information on usage and redistribution, and for a DISCLAIMER OF ALL
 // WARRANTIES, see the file, "LICENSE.txt," in this distribution.
*/

// Fork night C (2026-11-30): DRAG A THING between widgets, the parts that need neither Pd nor JUCE (unit-tested by
// Tests/mcp/thing_drag_test.cpp through scripts/test-bridge-safety.sh). Pictures: v45 (drag to play, wire to keep), v57 (her own things
// move, the toy box copies) in docs/research/ai-midi-face-v5/ of the MCP repo. The Lua side, word for word: docs/mcp-bridge/THING-DRAG.md.
//
// A pd-lua widget that holds the mouse (a press on it in Run) may hand a THING to PlugData while the button is still down:
//
//   ai-drag  start <ptr> <kind> <id> [<payload>...]          (pd.send("ai-drag", "list", {...}), from mouse_down or mouse_drag)
//
//   ptr      the widget's own address (self:object_id(): hex digits, as `ai-ask focus` sends it); only compared, never dereferenced
//   kind     what it is: a slug, [a-z][a-z0-9_-]*, at most kKindChars (card, flask, take, curve ...)
//   id       which one: a number, or a symbol of printable ASCII without blanks, at most kIdChars
//   payload  at most kPayloadAtoms atoms: numbers, or symbols of printable ASCII without blanks (at most kSymChars each); anything else
//            in the payload makes the whole start malformed (never half a thing)
//
// PlugData draws the thing under the pointer (the ghost), the widget gets no mouse_drag any more, and at the release everyone listening on
// `ai-drop` hears ONE of (the target and the source compare the address with their own, as with `focused <ptr>`):
//
//   drop    <target> <kind> <id> <x> <y> <source> [<payload>...]  the thing landed on the ai.* widget <target>, at (x, y) in ITS
//                                                                  widget-local unzoomed px (what its paint calls 0, 0); then
//   dragged <source> <kind> <id> taken <target>                    to the source, right after the drop, ONLY when the target took it:
//                                                                  inside its `drop` handler the target answers
//                                                                    ai-drag  took <target> <source>
//                                                                  (synchronously, before its handler returns). Then the source moves
//                                                                  it or keeps a copy: its own decision (v57: her own things move, the
//                                                                  toy box copies). No `took` = the source keeps it (never lost)
//   dragged <source> <kind> <id> none                              nothing took it (the glass, a box that is no ai.* widget, a widget
//                                                                  that did not answer `took`, a release before PlugData saw the start)
//
// and then the source's own mouse_up, as usual. A widget may drop onto itself (a card into its own talk line). Nothing is saved, nothing
// reaches the AI: a drop is the artist's hand, like a click.
//
// The receiver (MCPBridgeThingDrag.h) runs where Pd dispatches (the audio thread too), under the Pd lock: parsing and the queue below take
// no lock and allocate nothing.

#pragma once

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace mcp::drag {

constexpr int kKindChars = 16;
constexpr int kIdChars = 32;
constexpr int kSymChars = 64;
constexpr int kPayloadAtoms = 16;
constexpr int kPtrChars = 16;   // hex digits of an address
constexpr int kQueueSlots = 4;  // starts waiting for the message thread (one hand, one drag: 4 is plenty)

// An atom as the receiver hands it over (borrowed text, valid during the call).
struct InAtom {
    enum class Type { Float, Symbol, Other } type = Type::Other;
    double num = 0.0;
    char const* sym = nullptr;
};

// An atom kept in a start (owned text).
struct Atom {
    bool isFloat = true;
    double num = 0.0;
    char sym[kSymChars + 1] = {};
};

struct Start {
    std::uint64_t source = 0;
    char kind[kKindChars + 1] = {};
    Atom id;
    int payloadCount = 0;
    Atom payload[kPayloadAtoms];
};

inline bool kindOk(char const* s)
{
    if (!s || !(s[0] >= 'a' && s[0] <= 'z')) return false;
    std::size_t const n = std::strlen(s);
    if (n > static_cast<std::size_t>(kKindChars)) return false;
    for (std::size_t i = 1; i < n; ++i) {
        char const c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    }
    return true;
}

// Printable ASCII without a blank and without the characters Pd reads as syntax (; , $ \ { }), 1..maxChars long.
inline bool wordOk(char const* s, int maxChars)
{
    if (!s || !*s) return false;
    std::size_t const n = std::strlen(s);
    if (n > static_cast<std::size_t>(maxChars)) return false;
    for (std::size_t i = 0; i < n; ++i) {
        unsigned char const c = static_cast<unsigned char>(s[i]);
        if (c < 0x21 || c > 0x7e) return false;
        if (c == ';' || c == ',' || c == '$' || c == '\\' || c == '{' || c == '}') return false;
    }
    return true;
}

// The hex address a widget writes (1..16 hex digits, an optional 0x, not 0).
inline bool ptrParse(char const* text, std::uint64_t& out)
{
    if (!text) return false;
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) text += 2;
    std::uint64_t v = 0;
    int digits = 0;
    for (; *text; ++text, ++digits) {
        char const c = *text;
        int d = -1;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        if (d < 0 || digits >= kPtrChars) return false;
        v = (v << 4) | static_cast<std::uint64_t>(d);
    }
    if (digits == 0 || v == 0) return false;
    out = v;
    return true;
}

// The same address as lower-case hex digits, no 0x (out holds at least kPtrChars + 1). "" for 0.
inline void ptrText(std::uint64_t v, char* out, std::size_t outLen)
{
    if (!out || outLen == 0) return;
    out[0] = 0;
    if (v == 0) return;
    int const n = std::snprintf(out, outLen, "%llx", static_cast<unsigned long long>(v));
    if (n < 0 || static_cast<std::size_t>(n) >= outLen) out[0] = 0;
}

inline bool keepAtom(InAtom const& in, int maxChars, Atom& out)
{
    if (in.type == InAtom::Type::Float) {
        if (!std::isfinite(in.num)) return false;
        out.isFloat = true;
        out.num = in.num;
        out.sym[0] = 0;
        return true;
    }
    if (in.type == InAtom::Type::Symbol && wordOk(in.sym, maxChars)) {
        out.isFloat = false;
        out.num = 0.0;
        std::size_t const n = std::strlen(in.sym);
        std::memcpy(out.sym, in.sym, n);
        out.sym[n] = 0;
        return true;
    }
    return false;
}

// The atoms after the word `start`: <ptr> <kind> <id> [<payload>...]. False = malformed (out is then unspecified).
inline bool parseStart(int argc, InAtom const* argv, Start& out)
{
    out = Start {};
    if (argc < 3 || !argv) return false;
    if (argc - 3 > kPayloadAtoms) return false;
    if (argv[0].type != InAtom::Type::Symbol || !ptrParse(argv[0].sym, out.source)) return false;
    if (argv[1].type != InAtom::Type::Symbol || !kindOk(argv[1].sym)) return false;
    std::size_t const kn = std::strlen(argv[1].sym);
    std::memcpy(out.kind, argv[1].sym, kn);
    out.kind[kn] = 0;
    if (!keepAtom(argv[2], kIdChars, out.id)) return false;
    for (int i = 3; i < argc; ++i)
        if (!keepAtom(argv[i], kSymChars, out.payload[out.payloadCount++])) return false;
    return true;
}

// What reaches `ai-drop`, as atoms for the caller to turn into Pd atoms: a number, or a word (owned here).
struct OutAtom {
    bool isFloat = false;
    double num = 0.0;
    char sym[kSymChars + 1] = {};
};
constexpr int kMaxOutAtoms = 7 + kPayloadAtoms;

namespace detail {
inline void word(OutAtom& a, char const* s)
{
    a.isFloat = false;
    a.num = 0.0;
    std::snprintf(a.sym, sizeof(a.sym), "%s", s ? s : "");
}
inline void number(OutAtom& a, double v)
{
    a.isFloat = true;
    a.num = v;
    a.sym[0] = 0;
}
inline void copy(OutAtom& a, Atom const& in)
{
    if (in.isFloat) number(a, in.num);
    else word(a, in.sym);
}
inline void address(OutAtom& a, std::uint64_t v)
{
    char hex[kPtrChars + 1] = {};
    ptrText(v, hex, sizeof(hex));
    word(a, hex);
}
} // namespace detail

// `drop <target> <kind> <id> <x> <y> <source> [<payload>...]`; x, y rounded to whole px. Returns the count (0: no target, or no room).
inline int dropWords(Start const& s, std::uint64_t target, double x, double y, OutAtom* out, int cap)
{
    int const n = 7 + s.payloadCount;
    if (!out || target == 0 || s.source == 0 || cap < n || !std::isfinite(x) || !std::isfinite(y)) return 0;
    detail::word(out[0], "drop");
    detail::address(out[1], target);
    detail::word(out[2], s.kind);
    detail::copy(out[3], s.id);
    detail::number(out[4], std::round(x));
    detail::number(out[5], std::round(y));
    detail::address(out[6], s.source);
    for (int i = 0; i < s.payloadCount; ++i)
        detail::copy(out[7 + i], s.payload[i]);
    return n;
}

// `dragged <source> <kind> <id> taken <target>` (target != 0) or `dragged <source> <kind> <id> none`. Returns the count (0: no room).
inline int draggedWords(Start const& s, std::uint64_t target, OutAtom* out, int cap)
{
    int const n = target != 0 ? 6 : 5;
    if (!out || s.source == 0 || cap < n) return 0;
    detail::word(out[0], "dragged");
    detail::address(out[1], s.source);
    detail::word(out[2], s.kind);
    detail::copy(out[3], s.id);
    detail::word(out[4], target != 0 ? "taken" : "none");
    if (target != 0) detail::address(out[5], target);
    return n;
}

// The ghost's label: "<kind> <id>" (a number without its zero decimals), cut to fit `outLen`.
inline void ghostLabel(Start const& s, char* out, std::size_t outLen)
{
    if (!out || outLen == 0) return;
    if (s.id.isFloat) {
        double const v = s.id.num;
        if (v == std::floor(v) && std::fabs(v) < 1e15) std::snprintf(out, outLen, "%s %lld", s.kind, static_cast<long long>(v));
        else std::snprintf(out, outLen, "%s %g", s.kind, v);
    } else {
        std::snprintf(out, outLen, "%s %s", s.kind, s.id.sym);
    }
}

// Single producer (the Pd lock), single consumer (the message-thread pump). Fixed storage, no lock.
class StartQueue {
public:
    bool offer(Start const& s)
    {
        unsigned const head = writeIndex.load(std::memory_order_relaxed);
        unsigned const tail = readIndex.load(std::memory_order_acquire);
        if (head - tail >= static_cast<unsigned>(kQueueSlots)) {
            full.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        slots[head % kQueueSlots] = s;
        writeIndex.store(head + 1, std::memory_order_release);
        return true;
    }

    bool pop(Start& out)
    {
        unsigned const tail = readIndex.load(std::memory_order_relaxed);
        unsigned const head = writeIndex.load(std::memory_order_acquire);
        if (tail == head) return false;
        out = slots[tail % kQueueSlots];
        readIndex.store(tail + 1, std::memory_order_release);
        return true;
    }

    void noteMalformed() { malformed.fetch_add(1, std::memory_order_relaxed); }

    // `took <target> <source>`, said by a target inside its drop handler: kept until the GUI reads it right after the drop it delivered.
    void noteTook(std::uint64_t target, std::uint64_t source)
    {
        tookSource.store(source, std::memory_order_relaxed);
        tookTarget.store(target, std::memory_order_release);
    }
    void clearTook()
    {
        tookTarget.store(0, std::memory_order_relaxed);
        tookSource.store(0, std::memory_order_relaxed);
    }
    // Did `target` take the thing of `source` since clearTook()? Clears the mark.
    bool takeTook(std::uint64_t target, std::uint64_t source)
    {
        std::uint64_t const t = tookTarget.exchange(0, std::memory_order_acquire);
        std::uint64_t const s = tookSource.exchange(0, std::memory_order_relaxed);
        return t != 0 && t == target && s == source;
    }
    // The refusals since the last call (one console line from the pump).
    unsigned takeMalformed() { return malformed.exchange(0, std::memory_order_relaxed); }
    unsigned takeFull() { return full.exchange(0, std::memory_order_relaxed); }

private:
    Start slots[kQueueSlots];
    std::atomic<unsigned> writeIndex { 0 };
    std::atomic<unsigned> readIndex { 0 };
    std::atomic<unsigned> malformed { 0 };
    std::atomic<unsigned> full { 0 };
    std::atomic<std::uint64_t> tookTarget { 0 };
    std::atomic<std::uint64_t> tookSource { 0 };
};

// The atoms after the word `took`: <target> <source>. False = malformed.
inline bool parseTook(int argc, InAtom const* argv, std::uint64_t& target, std::uint64_t& source)
{
    target = source = 0;
    if (argc != 2 || !argv) return false;
    if (argv[0].type != InAtom::Type::Symbol || !ptrParse(argv[0].sym, target)) return false;
    if (argv[1].type != InAtom::Type::Symbol || !ptrParse(argv[1].sym, source)) return false;
    return true;
}

} // namespace mcp::drag
