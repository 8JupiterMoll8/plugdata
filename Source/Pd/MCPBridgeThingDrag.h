/*
 // Copyright (c) 2026 PlugData MCP Team
 // For information on usage and redistribution, and for a DISCLAIMER OF ALL
 // WARRANTIES, see the file, "LICENSE.txt," in this distribution.
*/

// Fork night C (2026-11-30): the `ai-drag` receiver (a widget hands PlugData a THING to drag; Source/Mcp/McpThingDrag.h has the words, the
// Lua side is docs/mcp-bridge/THING-DRAG.md). Bound and freed with the `ai-ask` receiver (while the bridge serves), the same way: a native
// CLASS_PD object on no canvas (MCPBridgeOwnReceivers.h lists its class as a bridge probe).
//
//   ai-drag start <ptr> <kind> <id> [<payload>...]   -> the queue; the bridge's message-thread pump (pumpWidgetAsks) hands it to the GUI
//                                                       (McpGuiHost::startThingDrag); a start nobody can take is answered on `ai-drop` with
//                                                       `dragged <ptr> <kind> <id> none` at once
//   ai-drag took <target> <source>                   -> the took mark, read by MCPBridge::deliverThingDrop right after the drop it sent
//                                                       (the target says it inside its drop handler: same call stack, same Pd lock)
//
// The receiver runs wherever Pd dispatches (the audio thread too), under the Pd lock: it reads the atoms, parses into fixed storage and
// offers to a lock-free queue (no lock, no allocation, no JUCE; scripts/test-bridge-safety.sh checks this file).

#pragma once

#include "Mcp/McpThingDrag.h"

#include <cstdint>
#include <cstring>

struct McpDragReceiver {
    t_object obj; // ob_pd at offset 0: bindable
    t_symbol* sym;
    mcp::drag::StartQueue* queue;
};

inline t_class* mcpDragReceiverClass = nullptr;

inline constexpr int kMcpDragReadAtoms = 3 + mcp::drag::kPayloadAtoms + 1; // one more than a start may hold: a longer one is seen as too long

inline void mcpDragOffer(McpDragReceiver* x, t_symbol* head, int argc, t_atom* argv)
{
    if (!x || !x->queue) return;
    char const* word = head ? head->s_name : nullptr;
    mcp::drag::InAtom in[kMcpDragReadAtoms];
    int n = 0;
    for (int i = 0; i < argc && n < kMcpDragReadAtoms; ++i, ++n) {
        if (argv[i].a_type == A_FLOAT) {
            in[n].type = mcp::drag::InAtom::Type::Float;
            in[n].num = static_cast<double>(argv[i].a_w.w_float);
        } else if (argv[i].a_type == A_SYMBOL && argv[i].a_w.w_symbol) {
            in[n].type = mcp::drag::InAtom::Type::Symbol;
            in[n].sym = argv[i].a_w.w_symbol->s_name;
        }
    }
    if (argc > kMcpDragReadAtoms) n = kMcpDragReadAtoms; // too long: parseStart refuses it
    if (word && std::strcmp(word, "start") == 0) {
        mcp::drag::Start parsed; // ~1.4 kB of fixed storage on the dispatching thread's stack (no allocation)
        if (mcp::drag::parseStart(n, in, parsed)) x->queue->offer(parsed);
        else x->queue->noteMalformed();
        return;
    }
    if (word && std::strcmp(word, "took") == 0) {
        std::uint64_t target = 0, source = 0;
        if (mcp::drag::parseTook(n, in, target, source)) x->queue->noteTook(target, source);
        else x->queue->noteMalformed();
        return;
    }
    x->queue->noteMalformed();
}

inline void mcpDragReceiverFree(McpDragReceiver* x)
{
    if (x->sym) {
        pd_unbind(&x->obj.ob_pd, x->sym);
        x->sym = nullptr;
    }
}

// pd.send("ai-drag", "list", {"start", ...}) arrives as a list whose first atom is the word; a [s ai-drag] message box `start ...` as the
// selector start.
inline void mcpDragReceiverAnything(McpDragReceiver* x, t_symbol* s, int argc, t_atom* argv)
{
    if (s == &s_list || s == &s_symbol) {
        if (argc >= 1 && argv[0].a_type == A_SYMBOL)
            mcpDragOffer(x, argv[0].a_w.w_symbol, argc - 1, argv + 1);
        else
            mcpDragOffer(x, nullptr, 0, nullptr);
        return;
    }
    mcpDragOffer(x, s, argc, argv);
}

inline void mcpDragReceiverList(McpDragReceiver* x, t_symbol*, int argc, t_atom* argv)
{
    mcpDragReceiverAnything(x, &s_list, argc, argv);
}

inline void mcpDragReceiverBang(McpDragReceiver* x)
{
    mcpDragOffer(x, nullptr, 0, nullptr);
}

inline void mcpDragReceiverFloat(McpDragReceiver* x, t_float)
{
    mcpDragOffer(x, nullptr, 0, nullptr);
}

// Caller holds the Pd lock. Idempotent.
inline void ensureMcpDragReceiverClass()
{
    if (mcpDragReceiverClass) return;
    mcpDragReceiverClass = class_new(gensym("mcp_ai_drag"), nullptr, reinterpret_cast<t_method>(mcpDragReceiverFree),
        sizeof(McpDragReceiver), CLASS_PD, static_cast<t_atomtype>(0));
    class_addbang(mcpDragReceiverClass, mcpDragReceiverBang);
    class_addfloat(mcpDragReceiverClass, reinterpret_cast<t_method>(mcpDragReceiverFloat));
    class_addlist(mcpDragReceiverClass, reinterpret_cast<t_method>(mcpDragReceiverList));
    class_addanything(mcpDragReceiverClass, reinterpret_cast<t_method>(mcpDragReceiverAnything));
}

// Caller holds the Pd lock.
inline McpDragReceiver* mcpBindDragReceiver(mcp::drag::StartQueue& queue)
{
    ensureMcpDragReceiverClass();
    auto* rec = reinterpret_cast<McpDragReceiver*>(pd_new(mcpDragReceiverClass));
    rec->sym = gensym("ai-drag");
    rec->queue = &queue;
    pd_bind(&rec->obj.ob_pd, rec->sym);
    return rec;
}

// Caller holds the Pd lock. The words go to whoever listens on `ai-drop` (every widget compares the address in the second atom with its
// own); false: nobody listens.
inline bool mcpSayOnAiDropLocked(mcp::drag::OutAtom const* words, int n)
{
    if (!words || n <= 0 || n > mcp::drag::kMaxOutAtoms) return false;
    t_symbol* const drop = gensym("ai-drop");
    if (!drop->s_thing) return false;
    t_atom atoms[mcp::drag::kMaxOutAtoms];
    for (int i = 0; i < n; ++i) {
        if (words[i].isFloat) SETFLOAT(&atoms[i], static_cast<t_float>(words[i].num));
        else SETSYMBOL(&atoms[i], gensym(words[i].sym));
    }
    pd_typedmess(drop->s_thing, &s_list, n, atoms);
    return true;
}

// The bridge's part, a member of McpWidgetAskState (MCPBridgeWidgetAsk.h).
struct McpThingDragState {
    mcp::drag::StartQueue queue;
    McpDragReceiver* receiver = nullptr;
    std::int64_t loggedMs = 0; // the last console line about refused words (at most one per kMcpDragLogGapMs)
};
inline constexpr std::int64_t kMcpDragLogGapMs = 5000;
