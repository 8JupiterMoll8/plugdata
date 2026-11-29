// Unit tests for the console symbol budget (Source/Mcp/McpSymbolBudget.h), JUCE-free (fork night B, 2026-11-29: the leak in
// McpTelemetry.cpp, a gensym per console line). Pd never frees a symbol, so every distinct console line forwarded to
// [r #plugdata_mcp_console] stayed in the symbol table for good. The budget bounds that:
//  - a line already seen is free (its symbol exists already);
//  - a new line is allowed while the budget lasts, then refused (the caller sends a fixed symbol instead);
//  - a line is cut to a fixed length first (a giant line is one bounded symbol), and the cut is what is counted.
// Build + run: scripts/test-bridge-safety.sh
#include "../../Source/Mcp/McpSymbolBudget.h"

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

namespace {

void budgetBoundsNewLines()
{
    mcp::SymbolBudget budget(3, 16);
    CHECK(budget.admit("a").has_value());
    CHECK(budget.admit("b").has_value());
    CHECK(budget.admit("a").has_value()); // seen: free
    CHECK(budget.admit("c").has_value());
    CHECK(!budget.admit("d").has_value()); // the fourth distinct line: refused
    CHECK(budget.admit("b").has_value());  // still free
    CHECK(budget.distinct() == 3);
}

void longLinesAreCut()
{
    mcp::SymbolBudget budget(10, 8);
    auto const a = budget.admit("0123456789abc");
    CHECK(a.has_value() && *a == "01234567");
    auto const b = budget.admit("01234567xyz"); // the same cut: the same symbol, no new one
    CHECK(b.has_value() && *b == "01234567");
    CHECK(budget.distinct() == 1);
}

void defaultsAreSane()
{
    mcp::SymbolBudget budget;
    CHECK(budget.capacity() >= 1000 && budget.capacity() <= 10000);
    CHECK(budget.maxChars() >= 200);
}

} // namespace

int main()
{
    budgetBoundsNewLines();
    longLinesAreCut();
    defaultsAreSane();
    if (failures != 0) {
        std::printf("symbol_budget_test: %d FAILED\n", failures);
        return 1;
    }
    std::printf("symbol_budget_test: OK\n");
    return 0;
}
