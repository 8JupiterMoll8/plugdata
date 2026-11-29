/*
 // Copyright (c) 2026 PlugData MCP Team
 // For information on usage and redistribution, and for a DISCLAIMER OF ALL
 // WARRANTIES, see the file, "LICENSE.txt," in this distribution.
*/
#pragma once

// A budget of distinct symbols (fork night B, 2026-11-29): the leak in McpHost::consoleMessage. Pd never frees a symbol, and every
// console line forwarded to [r #plugdata_mcp_console] was one gensym, so every distinct line (numbers, paths, pointers in it)
// stayed in Pd's symbol table for the life of the process. The budget lets a line through as its own symbol only while fewer than
// `capacity` distinct lines were let through (a line seen before is free: its symbol exists); past that the caller sends a fixed
// word instead. A line is first cut to `maxChars` bytes (at a UTF-8 boundary). Thread-safe (one mutex; the console runs on Pd's
// thread, the cost is a hash lookup per forwarded line). Tested by Tests/mcp/symbol_budget_test.cpp.

#include <cstddef>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>

namespace mcp {

class SymbolBudget {
public:
    explicit SymbolBudget(std::size_t capacity = 4096, std::size_t maxChars = 240)
        : cap(capacity)
        , chars(maxChars)
    {
    }

    /** The line as it may be interned (cut), or nothing when the budget is spent and the line is new. */
    std::optional<std::string> admit(std::string_view line)
    {
        std::string cut(cutUtf8(line, chars));
        std::lock_guard<std::mutex> const lock(mutex);
        if (seen.count(cut) != 0) return cut;
        if (seen.size() >= cap) return std::nullopt;
        seen.insert(cut);
        return cut;
    }

    std::size_t distinct() const
    {
        std::lock_guard<std::mutex> const lock(mutex);
        return seen.size();
    }
    std::size_t capacity() const { return cap; }
    std::size_t maxChars() const { return chars; }

    /** `text` cut to at most `n` bytes, never inside a UTF-8 sequence. */
    static std::string_view cutUtf8(std::string_view text, std::size_t n)
    {
        if (text.size() <= n) return text;
        std::size_t end = n;
        while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0u) == 0x80u)
            --end;
        return text.substr(0, end);
    }

private:
    std::size_t const cap;
    std::size_t const chars;
    mutable std::mutex mutex;
    std::unordered_set<std::string> seen;
};

} // namespace mcp
