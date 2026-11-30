// Fork night C: drag a thing between widgets, the parts that need neither Pd nor JUCE (Source/Mcp/McpThingDrag.h).
//  - `ai-drag start <ptr> <kind> <id> [<payload>...]`: what parses, what is malformed (never half a thing);
//  - `ai-drag took <target> <source>`;
//  - the words that reach `ai-drop`: drop / dragged taken / dragged none, and their exact atoms;
//  - the ghost's label;
//  - the queue (fixed slots, full = counted, FIFO) and the took mark (only the right target and source count, read once).
// Build + run: scripts/test-bridge-safety.sh
#include "../../Source/Mcp/McpThingDrag.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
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

using namespace mcp::drag;

namespace {

InAtom num(double v)
{
    InAtom a;
    a.type = InAtom::Type::Float;
    a.num = v;
    return a;
}

InAtom sym(char const* s)
{
    InAtom a;
    a.type = InAtom::Type::Symbol;
    a.sym = s;
    return a;
}

InAtom other()
{
    return InAtom {};
}

bool parse(std::vector<InAtom> const& atoms, Start& out)
{
    return parseStart(static_cast<int>(atoms.size()), atoms.data(), out);
}

std::string line(OutAtom const* a, int n)
{
    std::string s;
    for (int i = 0; i < n; ++i) {
        if (i) s += ' ';
        if (a[i].isFloat) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%g", a[i].num);
            s += buf;
        } else {
            s += a[i].sym;
        }
    }
    return s;
}

void startsParse()
{
    Start s;
    // a card from ai.midi5's drawer: kind card, id 3, a payload naming the track
    CHECK(parse({ sym("55d0c8a3b2a0"), sym("card"), num(3), sym("track"), num(2) }, s));
    CHECK(s.source == 0x55d0c8a3b2a0ULL && std::strcmp(s.kind, "card") == 0 && s.id.isFloat && s.id.num == 3.0);
    CHECK(s.payloadCount == 2 && !s.payload[0].isFloat && std::strcmp(s.payload[0].sym, "track") == 0 && s.payload[1].num == 2.0);
    // a flask: the id is its name; 0x is fine, upper-case hex too
    CHECK(parse({ sym("0x55D0C8A3B2A0"), sym("flask"), sym("rainy-night") }, s));
    CHECK(s.source == 0x55d0c8a3b2a0ULL && !s.id.isFloat && std::strcmp(s.id.sym, "rainy-night") == 0 && s.payloadCount == 0);
    // kinds: a slug, 16 at most
    CHECK(parse({ sym("1"), sym("take_2-b"), num(1) }, s));
    CHECK(parse({ sym("1"), sym("abcdefghijklmnop"), num(1) }, s));
    CHECK(!parse({ sym("1"), sym("abcdefghijklmnopq"), num(1) }, s));
    for (char const* bad : { "Card", "9card", "-card", "card!", "ca rd", "" })
        CHECK(!parse({ sym("1"), sym(bad), num(1) }, s));
    // the payload: 16 atoms at most
    std::vector<InAtom> full { sym("1"), sym("card"), num(1) };
    for (int i = 0; i < kPayloadAtoms; ++i) full.push_back(num(i));
    CHECK(parse(full, s) && s.payloadCount == kPayloadAtoms);
    full.push_back(num(99));
    CHECK(!parse(full, s));
}

void startsRefused()
{
    Start s;
    CHECK(!parse({}, s));
    CHECK(!parse({ sym("1"), sym("card") }, s));              // no id
    CHECK(!parse({ num(1), sym("card"), num(1) }, s));         // the address as a number
    CHECK(!parse({ sym("0"), sym("card"), num(1) }, s));       // address 0
    CHECK(!parse({ sym("xyz"), sym("card"), num(1) }, s));     // not hex
    CHECK(!parse({ sym("12345678901234567"), sym("card"), num(1) }, s)); // 17 digits
    CHECK(!parse({ sym("1"), num(4), num(1) }, s));            // kind a number
    CHECK(!parse({ sym("1"), sym("card"), other() }, s));      // a pointer atom as id
    CHECK(!parse({ sym("1"), sym("card"), num(std::numeric_limits<double>::infinity()) }, s));
    // an id of 33 characters, a payload word with Pd syntax or a blank: the whole start goes (never half a thing)
    CHECK(!parse({ sym("1"), sym("card"), sym("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa") }, s));
    CHECK(parse({ sym("1"), sym("card"), sym("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa") }, s));
    for (char const* bad : { "a;b", "a,b", "$1", "a\\b", "{x}", "a b", "\x7f", "" })
        CHECK(!parse({ sym("1"), sym("card"), num(1), sym(bad) }, s));
    std::string const long64(64, 'x'), long65(65, 'x');
    CHECK(parse({ sym("1"), sym("card"), num(1), sym(long64.c_str()) }, s));
    CHECK(!parse({ sym("1"), sym("card"), num(1), sym(long65.c_str()) }, s));
    CHECK(!parse({ sym("1"), sym("card"), num(1), other() }, s));
    CHECK(!parseStart(3, nullptr, s));
}

void tookParses()
{
    std::uint64_t t = 0, src = 0;
    std::vector<InAtom> ok { sym("abc"), sym("0x55d0") };
    CHECK(parseTook(2, ok.data(), t, src) && t == 0xabc && src == 0x55d0);
    std::vector<InAtom> bad1 { sym("abc") };
    CHECK(!parseTook(1, bad1.data(), t, src));
    std::vector<InAtom> bad2 { sym("abc"), num(3) };
    CHECK(!parseTook(2, bad2.data(), t, src));
    std::vector<InAtom> bad3 { sym("abc"), sym("1"), sym("2") };
    CHECK(!parseTook(3, bad3.data(), t, src));
}

void dropWordsExact()
{
    Start s;
    CHECK(parse({ sym("55d0c8a3b2a0"), sym("card"), num(3), sym("track"), num(2) }, s));
    OutAtom out[kMaxOutAtoms];
    int n = dropWords(s, 0x7f0011223344ULL, 120.4, 287.6, out, kMaxOutAtoms);
    CHECK(n == 9);
    CHECK(line(out, n) == "drop 7f0011223344 card 3 120 288 55d0c8a3b2a0 track 2");
    CHECK(out[3].isFloat && out[4].isFloat && !out[1].isFloat && !out[6].isFloat);
    // no target, no room, a coordinate that is not a number: nothing
    CHECK(dropWords(s, 0, 1, 1, out, kMaxOutAtoms) == 0);
    CHECK(dropWords(s, 1, 1, 1, out, 8) == 0);
    CHECK(dropWords(s, 1, std::numeric_limits<double>::quiet_NaN(), 1, out, kMaxOutAtoms) == 0);

    n = draggedWords(s, 0x7f0011223344ULL, out, kMaxOutAtoms);
    CHECK(n == 6 && line(out, n) == "dragged 55d0c8a3b2a0 card 3 taken 7f0011223344");
    n = draggedWords(s, 0, out, kMaxOutAtoms);
    CHECK(n == 5 && line(out, n) == "dragged 55d0c8a3b2a0 card 3 none");
    CHECK(draggedWords(s, 0, out, 4) == 0);

    Start f;
    CHECK(parse({ sym("ab"), sym("flask"), sym("rainy-night") }, f));
    n = dropWords(f, 0xcd, 0, 0, out, kMaxOutAtoms);
    CHECK(n == 7 && line(out, n) == "drop cd flask rainy-night 0 0 ab");
}

void labels()
{
    Start s;
    char buf[48];
    CHECK(parse({ sym("1"), sym("card"), num(3) }, s));
    ghostLabel(s, buf, sizeof(buf));
    CHECK(std::strcmp(buf, "card 3") == 0);
    CHECK(parse({ sym("1"), sym("card"), num(2.5) }, s));
    ghostLabel(s, buf, sizeof(buf));
    CHECK(std::strcmp(buf, "card 2.5") == 0);
    CHECK(parse({ sym("1"), sym("flask"), sym("rainy-night") }, s));
    ghostLabel(s, buf, sizeof(buf));
    CHECK(std::strcmp(buf, "flask rainy-night") == 0);
    char tiny[6];
    ghostLabel(s, tiny, sizeof(tiny));
    CHECK(std::strcmp(tiny, "flask") == 0);
}

void queueAndTook()
{
    static StartQueue q; // big: not on the stack
    Start s, got;
    CHECK(!q.pop(got));
    for (int i = 1; i <= kQueueSlots; ++i) {
        s.source = static_cast<std::uint64_t>(i);
        CHECK(q.offer(s));
    }
    s.source = 99;
    CHECK(!q.offer(s));
    CHECK(q.takeFull() == 1 && q.takeFull() == 0);
    for (int i = 1; i <= kQueueSlots; ++i)
        CHECK(q.pop(got) && got.source == static_cast<std::uint64_t>(i));
    CHECK(!q.pop(got));
    q.noteMalformed();
    q.noteMalformed();
    CHECK(q.takeMalformed() == 2 && q.takeMalformed() == 0);

    // took: only the right target AND source count, and it is read once
    q.clearTook();
    CHECK(!q.takeTook(5, 6));
    q.noteTook(5, 6);
    CHECK(!q.takeTook(5, 7)); // another source's drop: no (and the mark is gone)
    CHECK(!q.takeTook(5, 6));
    q.noteTook(5, 6);
    CHECK(q.takeTook(5, 6));
    CHECK(!q.takeTook(5, 6));
    q.noteTook(4, 6);
    q.clearTook();
    CHECK(!q.takeTook(4, 6));
}

void ptrRoundTrip()
{
    char hex[kPtrChars + 1];
    ptrText(0x55d0c8a3b2a0ULL, hex, sizeof(hex));
    CHECK(std::strcmp(hex, "55d0c8a3b2a0") == 0);
    std::uint64_t v = 0;
    CHECK(ptrParse(hex, v) && v == 0x55d0c8a3b2a0ULL);
    ptrText(0, hex, sizeof(hex));
    CHECK(hex[0] == 0);
    ptrText(~0ULL, hex, sizeof(hex));
    CHECK(std::strcmp(hex, "ffffffffffffffff") == 0);
    char small[4];
    ptrText(0x55d0c8a3b2a0ULL, small, sizeof(small));
    CHECK(small[0] == 0);
}

} // namespace

int main()
{
    startsParse();
    startsRefused();
    tookParses();
    dropWordsExact();
    labels();
    queueAndTook();
    ptrRoundTrip();
    if (failures) {
        std::printf("thing_drag_test: %d FAILED\n", failures);
        return 1;
    }
    std::printf("thing_drag_test: ok\n");
    return 0;
}
