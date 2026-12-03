/*
 // Copyright (c) 2026 PlugData MCP Team
 // For information on usage and redistribution, and for a DISCLAIMER OF ALL
 // WARRANTIES, see the file, "LICENSE.txt," in this distribution.
*/

// Bridge commands: object values, parameters, census and wiring reads (Plan 3 P3.3): handlers moved unchanged out of MCPBridge::handlePdDomain.

#include "MCPBridgeCmdCommon.h"
#include "MCPBridgeObjectValues.h"
#include "Mcp/McpLuaReload.h" // night 2026-12-03: /pd/lua_reload, what the reply may claim

void MCPBridge::pdObjSet(const juce::String& action, const juce::OSCMessage& msg)
{
    // /pd/obj_set <canvas> <corrId> <tempId> <inlet> <selector> <argc> <atoms...>
    // Live property/parameter set on a SPECIFIC object by tempId.
    //   inlet : <=0 = object inlet 0 (pd_typedmess); >=1 = physical inlet
    //   atoms : floats as-is; symbols tagged "s:name"
    // reply: 1.0 [optional "structural:<sel>" warning] | "error: ..."
    if (msg.size() >= 6 && processor) {
        auto canvasName = normalizeCanvas(getArgString(msg[0]));
        auto correlationId = getArgString(msg[1]);
        auto tempId = getArgString(msg[2]);
        int inlet = static_cast<int>(getArgFloat(msg[3]));
        auto selector = getArgString(msg[4]);
        if (selector.startsWith("s:")) selector = selector.substring(2);
        int argc = static_cast<int>(getArgFloat(msg[5]));
        int cursor = 6;

        std::vector<t_atom> atoms;
        if (argc > 0) atoms.reserve(static_cast<size_t>(argc));
        for (int a = 0; a < argc && cursor < msg.size(); a++) {
            auto const& arg = msg[cursor++];
            t_atom at;
            if (arg.isFloat32() || arg.isInt32()) SETFLOAT(&at, getArgFloat(arg));
            else {
                auto s = getArgString(arg);
                if (s.startsWith("s:")) s = s.substring(2);
                SETSYMBOL(&at, gensym(s.toRawUTF8()));
            }
            atoms.push_back(at);
        }

        juce::String err, warning;
        {
            processor->setThis(); // this worker thread may never have selected the Pd instance
            sys_lock();
            t_canvas* cnv = processor->getMcp()->getCanvasBySymbol(canvasName);
            t_gobj* g = processor->getMcp()->resolveStableId(canvasName, tempId);
            if (g && !mcpGobjIsLive(cnv, g)) g = nullptr; // stale → treat as unknown
            bool const intact = processor->getMcp()->aiIntact(g); // P12a: the AI's own tuning stays the AI's
            unsigned int const seqBefore = mcp_last_seq(); // slice 3: what this dispatch delivered is the AI's
            err = mcpObjSetCore(g, tempId, inlet, selector, atoms, &warning);
            processor->getMcp()->noteAiSeqRange(seqBefore, mcp_last_seq());
            processor->getMcp()->restampAfterAiChange(g, intact);
            if (err.isEmpty() && mcpIsGuiValueSet(inlet, selector)) processor->getMcp()->noteAiGuiValue(g); // slice 3: handMoved
            sys_unlock();
        }

        juce::OSCMessage reply { juce::OSCAddressPattern("/pd/obj_set/reply/" + correlationId) };
        if (err.isNotEmpty()) reply.addArgument(err);
        else { reply.addArgument(1.0f); if (warning.isNotEmpty()) reply.addArgument(warning); }
        sender.send(reply);
    }
    return;
}

void MCPBridge::pdObjRelabel(const juce::String& action, const juce::OSCMessage& msg)
{
    // /pd/obj_relabel <canvas> <corrId> <tempId> <text>
    // Rewrite a TEXT object's creation text (the printed label) WITHOUT recreating
    // it, so a live `set` can also make the number truthful — no recompile/dropout.
    // (getText() reads te_binbuf live, so the label repaints automatically.)
    // Reply: /pd/obj_relabel/reply/<corrId> <1|0>
    auto canvasName    = normalizeCanvas(getArgString(msg[0]));
    auto correlationId = msg.size() > 1 ? getArgString(msg[1]) : "0";
    auto tempId        = msg.size() > 2 ? getArgString(msg[2]) : juce::String();
    auto newText       = msg.size() > 3 ? getArgString(msg[3]) : juce::String();

    t_canvas* cnv = processor->getMcp()->getCanvasBySymbol(canvasName);
    if (!cnv) { sendReply("/pd/obj_relabel/reply/" + correlationId, 0.0f); return; }

    int ok = 0;
    sys_lock();
    t_gobj* g = processor->getMcp()->resolveStableId(canvasName, tempId);
    if (g && pd::Interface::isTextObject(g) && newText.isNotEmpty()) {
        auto* t = reinterpret_cast<t_text*>(g);
        if (t->te_binbuf) {
            bool const intact = processor->getMcp()->aiIntact(g); // P12a
            auto const textBefore = mcpAnswerBoxText(g); // fork night A: the after-answer's "2400 was"
            binbuf_clear(t->te_binbuf);
            binbuf_text(t->te_binbuf, newText.toRawUTF8(), newText.getNumBytesAsUTF8());
            processor->getMcp()->answerMarks.noteChanged(cnv, g, g, textBefore, mcpAnswerBoxText(g), mcp::answerNowMs());
            canvas_dirty(cnv, 1);
            processor->getMcp()->restampAfterAiChange(g, intact);
            ok = 1;
        }
    }
    sys_unlock();

    // NOTE: rewriting te_binbuf updates the STORED text (props/save). The
    // on-screen label is pulled lazily on the message thread by
    // TextBase::render()/updateTextLayout() via syncTextFromPd() — never
    // poke gui objects from the bridge (see 61c0c12f0 crash, reverted in
    // 0b75486d6). A repaint is enough to trigger it; on the message thread
    // (P3.4 S3: repaintView may open a tab: 2 JUCE assertions per call before).
    if (ok) {
        // Re-measure the box on the message thread (a repaint alone left the old text on screen). THREADING rule 13:
        // through postMessage (it carries the request's work token), never a bare callAsync.
        postMessage([proc = processor, cnv, g] {
            sys_lock();
            bool const live = mcpCanvasIsLive(cnv);
            sys_unlock();
            if (live) proc->getMcp()->gui().refreshObjectText(cnv, g);
        });
    } else {
        mcpRepaintViewLater(processor, cnv);
    }
    sendReply("/pd/obj_relabel/reply/" + correlationId, static_cast<float>(ok));
    return;
}

void MCPBridge::pdObjSetBatch(const juce::String& action, const juce::OSCMessage& msg)
{
    // /pd/obj_set_batch <canvas> <corrId> <count> [tempId inlet selector argc atoms...] * count
    // reply: JSON { ok, total, results:[{tempId,selector,ok,[detail|warning],delivered,console,readBack}] }
    // (slice 3, capability set_delivery: MCPBridgeObjectValues.h mcpPutDelivery)
    if (msg.size() >= 3 && processor) {
        auto canvasName = normalizeCanvas(getArgString(msg[0]));
        auto correlationId = getArgString(msg[1]);
        int count = static_cast<int>(getArgFloat(msg[2]));
        int cursor = 3;
        int okCount = 0;
        juce::Array<juce::var> results;

        processor->setThis(); // review M5: this worker thread may never have selected the Pd instance (as pdObjSet)
        {
            McpHost::PdLockScope lock(*processor); // delta review 5: RAII (an exception never leaves Pd locked)
            t_canvas* cnv = processor->getMcp()->getCanvasBySymbol(canvasName); // slice 3: liveness + read-back
            for (int i = 0; i < count && cursor < msg.size(); i++) {
                auto tempId = getArgString(msg[cursor++]);
                int inlet = (cursor < msg.size()) ? static_cast<int>(getArgFloat(msg[cursor++])) : 0;
                auto selector = (cursor < msg.size()) ? getArgString(msg[cursor++]) : juce::String();
                if (selector.startsWith("s:")) selector = selector.substring(2);
                int argc = (cursor < msg.size()) ? static_cast<int>(getArgFloat(msg[cursor++])) : 0;
                std::vector<t_atom> atoms;
                for (int a = 0; a < argc && cursor < msg.size(); a++) {
                    auto const& arg = msg[cursor++];
                    t_atom at;
                    if (arg.isFloat32() || arg.isInt32()) SETFLOAT(&at, getArgFloat(arg));
                    else {
                        auto s = getArgString(arg);
                        if (s.startsWith("s:")) s = s.substring(2);
                        SETSYMBOL(&at, gensym(s.toRawUTF8()));
                    }
                    atoms.push_back(at);
                }
                juce::String warning;
                t_gobj* g = processor->getMcp()->resolveStableId(canvasName, tempId);
                if (g && !mcpGobjIsLive(cnv, g)) g = nullptr; // slice 3: a stale id is unknown (never a dangling read-back)
                bool const intact = processor->getMcp()->aiIntact(g); // P12a: the AI's own tuning stays the AI's
                auto* host = processor->getMcp();
                uint64_t const consoleBefore = host->consoleSeqNow(); // slice 3: delivery = no console line while delivered
                unsigned int const seqBefore = mcp_last_seq();
                auto err = mcpObjSetCore(g, tempId, inlet, selector, atoms, &warning);
                unsigned int const seqAfter = mcp_last_seq();
                host->noteAiSeqRange(seqBefore, seqAfter);
                processor->getMcp()->restampAfterAiChange(g, intact);
                if (err.isEmpty() && mcpIsGuiValueSet(inlet, selector)) processor->getMcp()->noteAiGuiValue(g); // slice 3: handMoved
                auto* ro = new juce::DynamicObject();
                ro->setProperty("tempId", tempId);
                ro->setProperty("selector", selector);
                if (err.isNotEmpty()) { ro->setProperty("ok", false); ro->setProperty("detail", err); }
                else { ro->setProperty("ok", true); okCount++; if (warning.isNotEmpty()) ro->setProperty("warning", warning); }
                if (err.isNotEmpty()) {
                    ro->setProperty("delivered", false);
                    ro->setProperty("console", juce::Array<juce::var>());
                    ro->setProperty("readBack", juce::var());
                } else {
                    mcpPutDelivery(ro, host, cnv, g, inlet, consoleBefore, seqBefore, seqAfter);
                }
                results.add(juce::var(ro));
            }
        } // review M2: the Pd lock ends with the loop; the reply is built and sent without it

        auto* root = new juce::DynamicObject();
        root->setProperty("ok", okCount);
        root->setProperty("total", count);
        root->setProperty("results", results);
        sendReply("/pd/obj_set_batch/reply/" + correlationId, juce::JSON::toString(juce::var(root)));
    }
    return;
}

void MCPBridge::pdParamGet(const juce::String& action, const juce::OSCMessage& msg)
{
    // /pd/param_get <name> <corrId>
    // reply: JSON { name, found, atoms:[...] }  (last value posted via /param or delivered by /pd/send_checked)
    if (msg.size() >= 1) {
        auto name = getArgString(msg[0]);
        auto correlationId = msg.size() > 1 ? getArgString(msg[1]) : juce::String("0");
        std::vector<t_atom> atoms; bool found = false;
        {
            std::lock_guard<std::mutex> lk(s_paramShadowMutex);
            auto it = s_paramShadow.find(name.toStdString());
            if (it != s_paramShadow.end()) { atoms = it->second; found = true; }
        }
        auto* root = new juce::DynamicObject();
        root->setProperty("name", name);
        root->setProperty("found", found);
        juce::Array<juce::var> arr;
        for (auto const& a : atoms) {
            if (a.a_type == A_SYMBOL) arr.add(juce::String::fromUTF8(a.a_w.w_symbol ? a.a_w.w_symbol->s_name : ""));
            else arr.add((double) a.a_w.w_float);
        }
        root->setProperty("atoms", arr);
        sendReply("/pd/param_get/reply/" + correlationId, juce::JSON::toString(juce::var(root)));
    }
    return;
}

void MCPBridge::pdParams(const juce::String& action, const juce::OSCMessage& msg)
{
    // /pd/params <canvas> <corrId>
    // List knob-bound named parameters: [{ tempId, name, value, min, max }]
    if (msg.size() >= 2 && processor) {
        auto canvasName = normalizeCanvas(getArgString(msg[0]));
        auto correlationId = getArgString(msg[1]);
        juce::Array<juce::var> arr;
        {
            sys_lock();
            t_canvas* cnv = processor->getMcp()->getCanvasBySymbol(canvasName);
            if (cnv) {
                // Collect knob-bound params, DESCENDING into placed
                // subpatches / abstractions (GOP/MERDA modules keep their
                // knobs inside the abstraction canvas, not on the root).
                // #43: without recursion, props params found 0 for every
                // generated module. Each descended param is tagged with its
                // OWNING module tempId so callers (auto_map) can scope to a
                // single module — C++ is the truth, TS must not re-derive.
                auto findTempId = [&](t_gobj* y) -> juce::String {
                    return juce::String(processor->getMcp()->identity.idOf(y));
                };
                std::function<void(t_canvas*, int, juce::String)> collect =
                    [&](t_canvas* c, int depth, juce::String owner) {
                        if (!c || depth > 4) return;
                        for (t_gobj* y = c->gl_list; y; y = y->g_next) {
                            if (pd_class(&y->g_pd) == canvas_class) {
                                juce::String subId = findTempId(y);
                                collect(reinterpret_cast<t_canvas*>(y), depth + 1,
                                        owner.isNotEmpty() ? owner : subId);
                                continue;
                            }
                            juce::String cn = juce::String::fromUTF8(class_getname(pd_class(&y->g_pd))).toLowerCase();
                            t_object* guiObj = pd::Interface::checkObject(y);
                            McpGuiParam gp;
                            if (!guiObj || !mcpGetGuiParam(cn, guiObj, gp)) continue;
                            auto* o = new juce::DynamicObject();
                            o->setProperty("tempId", findTempId(y));
                            o->setProperty("owner", owner);
                            o->setProperty("name", gp.name);
                            o->setProperty("value", gp.value);
                            o->setProperty("min", gp.min);
                            o->setProperty("max", gp.max);
                            arr.add(juce::var(o));
                        }
                    };
                collect(cnv, 0, {});
            }
            sys_unlock();
        }
        auto* root = new juce::DynamicObject();
        root->setProperty("params", arr);
        sendReply("/pd/params/reply/" + correlationId, juce::JSON::toString(juce::var(root)));
    }
    return;
}

void MCPBridge::pdParamSetName(const juce::String& action, const juce::OSCMessage& msg)
{
    // /pd/param_set_name <canvas> <corrId> <name> <value>
    if (msg.size() >= 4 && processor) {
        auto canvasName = normalizeCanvas(getArgString(msg[0]));
        auto correlationId = getArgString(msg[1]);
        auto name = getArgString(msg[2]);
        float value = getArgFloat(msg[3]);
        // Optional owner scope: when given, only knobs in THAT module are
        // set (avoids fan-out across modules sharing a param name).
        juce::String ownerFilter = msg.size() > 4 ? getArgString(msg[4]) : juce::String();
        int applied = 0;
        {
            sys_lock();
            t_canvas* cnv = processor->getMcp()->getCanvasBySymbol(canvasName);
            if (cnv) {
                // Descend into placed subpatches/abstractions so a param
                // INSIDE a GOP/MERDA module can be set by name (#43).
                auto findTempId = [&](t_gobj* y) -> juce::String {
                    return juce::String(processor->getMcp()->identity.idOf(y));
                };
                std::function<void(t_canvas*, int, juce::String)> applyParam =
                    [&](t_canvas* c, int depth, juce::String owner) {
                        if (!c || depth > 4) return;
                        for (t_gobj* y = c->gl_list; y; y = y->g_next) {
                            if (pd_class(&y->g_pd) == canvas_class) {
                                juce::String subId = findTempId(y);
                                applyParam(reinterpret_cast<t_canvas*>(y), depth + 1,
                                           owner.isNotEmpty() ? owner : subId);
                                continue;
                            }
                            if (ownerFilter.isNotEmpty() && owner != ownerFilter) continue;
                            juce::String cn = juce::String::fromUTF8(class_getname(pd_class(&y->g_pd))).toLowerCase();
                            t_object* o = pd::Interface::checkObject(y);
                            McpGuiParam gp;
                            if (!o || !mcpGetGuiParam(cn, o, gp)) continue;
                            if (gp.name != name) continue;
                            t_atom a; SETFLOAT(&a, value);
                            pd_typedmess(reinterpret_cast<t_pd*>(o), gensym("float"), 1, &a);
                            applied++;
                        }
                    };
                applyParam(cnv, 0, {});
            }
            sys_unlock();
        }
        if (applied > 0) {
            juce::OSCMessage reply { juce::OSCAddressPattern("/pd/param_set_name/reply/" + correlationId) };
            reply.addArgument(static_cast<float>(applied));
            if (applied > 1)
                reply.addArgument(juce::String("fanout: matched ") + juce::String(applied) + " knobs");
            sender.send(reply);
        } else {
            sendReply("/pd/param_set_name/reply/" + correlationId,
                      juce::String("error: param '") + name + "' not found");
        }
    }
    return;
}

void MCPBridge::pdObjGetBatch(const juce::String& action, const juce::OSCMessage& msg)
{
    // /pd/obj_get_batch <canvas> <corrId> <count> [tempId...]
    // reply JSON: { values: { <tempId>: {type,text,props} | {error} } }
    if (msg.size() >= 3 && processor) {
        auto canvasName = normalizeCanvas(getArgString(msg[0]));
        auto correlationId = getArgString(msg[1]);
        int count = static_cast<int>(getArgFloat(msg[2]));
        int cursor = 3;
        auto* values = new juce::DynamicObject();
        {
            sys_lock();
            t_canvas* cnv = processor->getMcp()->getCanvasBySymbol(canvasName);
            for (int i = 0; i < count && cursor < msg.size(); i++) {
                auto tempId = getArgString(msg[cursor++]);
                t_gobj* gobj = processor->getMcp()->resolveStableId(canvasName, tempId);
                if (gobj && !mcpGobjIsLive(cnv, gobj)) gobj = nullptr; // stale → unknown
                if (gobj) {
                    auto* o = new juce::DynamicObject();
                    mcpFillObjectJson(gobj, o);
                    values->setProperty(tempId, juce::var(o));
                } else {
                    auto* o = new juce::DynamicObject();
                    o->setProperty("error", "unknown tempId");
                    values->setProperty(tempId, juce::var(o));
                }
            }
            sys_unlock();
        }
        auto* root = new juce::DynamicObject();
        root->setProperty("values", juce::var(values));
        sendReply("/pd/obj_get_batch/reply/" + correlationId, juce::JSON::toString(juce::var(root)));
    }
    return;
}

void MCPBridge::pdObjGet(const juce::String& action, const juce::OSCMessage& msg)
{
    // /pd/obj_get <canvas> <corrId> <tempId>  ->  {type, text, props}
    // `text` = saved constructor args; `props` = live fields for known GUI classes.
    if (msg.size() >= 3 && processor) {
        auto canvasName = normalizeCanvas(getArgString(msg[0]));
        auto correlationId = getArgString(msg[1]);
        auto tempId = getArgString(msg[2]);

        juce::String json;
        {
            sys_lock();
            t_canvas* cnv = processor->getMcp()->getCanvasBySymbol(canvasName);
            t_gobj* gobj = processor->getMcp()->resolveStableId(canvasName, tempId);
            if (gobj && !mcpGobjIsLive(cnv, gobj)) gobj = nullptr; // stale → unknown
            if (gobj) json = mcpBuildObjJson(gobj);
            sys_unlock();
        }

        if (json.isEmpty())
            sendReply("/pd/obj_get/reply/" + correlationId,
                      juce::String("error: unknown tempId '") + tempId + "'");
        else
            sendReply("/pd/obj_get/reply/" + correlationId, json);
    }
    return;
}

void MCPBridge::pdCensus(const juce::String& action, const juce::OSCMessage& msg)
{
    if (msg.size() >= 1 && processor) {
        mcp::SysList atoms; // P3.4 S7: plain values, no Pd symbols
        auto canvasName = normalizeCanvas(getArgString(msg[0]));
        auto correlationId = msg.size() > 1 ? getArgString(msg[1]) : "0";
        atoms.add(juce::String(canvasName));
        atoms.add(juce::String(correlationId));
        processor->getMcp()->callSys("mcp_census", atoms);
    }
    return;
}

void MCPBridge::pdTypeof(const juce::String& action, const juce::OSCMessage& msg)
{
    // /pd/typeof <canvasName> <tempId_or_index> <correlationId>
    // Returns: /pd/typeof/reply/<corrId> <className> <objectText>
    // Reads the object's class name and binbuf text directly from structs.
    if (msg.size() >= 3 && processor) {
        auto canvasName = normalizeCanvas(getArgString(msg[0]));
        auto targetId = getArgString(msg[1]);
        auto correlationId = getArgString(msg[2]);

        sys_lock();
        t_canvas* cnv = processor->getMcp()->getCanvasBySymbol(canvasName);

        if (!cnv) {
            sys_unlock();
            sendReply("/pd/typeof/error/" + correlationId, "Canvas not found: " + canvasName);
            return;
        }

        // P5.1 sink floor: an MCP ref is a tempId or nothing (no gl_list index fallback).
        t_gobj* gobj = processor->getMcp()->resolveStableId(canvasName, targetId);

        if (!gobj) {
            sys_unlock();
            sendReply("/pd/typeof/error/" + correlationId, "Object not found: " + targetId);
            return;
        }

        // Get class name from the object's pd struct
        juce::String className = juce::String::fromUTF8(class_getname(pd_class(&gobj->g_pd)));

        // PRD §2.1: canvas-class objects (subpatch/abstraction wrappers).
        // NOTE: class_getname(canvas_class) is "canvas" in Pd, not "pd" —
        // normalize to the census vocabulary. Resolve the real loaded-file
        // name (MERDA .m~ / .pd abstraction) via the shared helper so
        // /pd/typeof is uniformly useful; inline [pd foo] stays "pd".
        if (pd_class(&gobj->g_pd) == canvas_class) {
            juce::String abstractName;
            if (pd::getAbstractionFileName(gobj, abstractName)) {
                className = abstractName;
            } else {
                className = "pd";
            }
        }

        // Get object text from binbuf (e.g. "osc~ 440", "vcf~ 1200 5")
        juce::String objectText;
        t_object* obj = pd::Interface::checkObject(gobj);
        if (obj) {
            char* text = nullptr;
            int len = 0;
            mcpGetObjectText(obj, &text, &len);
            if (text && len > 0) {
                objectText = juce::String::fromUTF8(text, len);
                freebytes(text, len);
            }
        }

        // Get position
        int x = 0, y = 0, w = 0, h = 0;
        pd::Interface::getObjectBounds(cnv, gobj, &x, &y, &w, &h);

        sys_unlock();

        juce::OSCMessage reply { juce::OSCAddressPattern("/pd/typeof/reply/" + correlationId) };
        reply.addArgument(className);
        reply.addArgument(objectText);
        reply.addArgument(static_cast<int32>(x));
        reply.addArgument(static_cast<int32>(y));
        reply.addArgument(static_cast<int32>(w));
        reply.addArgument(static_cast<int32>(h));
        sender.send(reply);
    }
    return;
}

void MCPBridge::pdPorts(const juce::String& action, const juce::OSCMessage& msg)
{
    // /pd/ports <canvasName> <tempId_or_index> <correlationId>
    // Returns: /pd/ports/reply/<corrId> <numInlets> <numOutlets> <inletTypes...> <outletTypes...>
    // inletTypes/outletTypes: "s" for signal, "c" for control
    if (msg.size() >= 3 && processor) {
        auto canvasName = normalizeCanvas(getArgString(msg[0]));
        auto targetId = getArgString(msg[1]);
        auto correlationId = getArgString(msg[2]);

        sys_lock();
        t_canvas* cnv = processor->getMcp()->getCanvasBySymbol(canvasName);

        if (!cnv) {
            sys_unlock();
            sendReply("/pd/ports/error/" + correlationId, "Canvas not found: " + canvasName);
            return;
        }

        // P5.1 sink floor: an MCP ref is a tempId or nothing (no gl_list index fallback).
        t_gobj* gobj = processor->getMcp()->resolveStableId(canvasName, targetId);

        if (!gobj) {
            sys_unlock();
            sendReply("/pd/ports/error/" + correlationId, "Object not found: " + targetId);
            return;
        }

        t_object* obj = pd::Interface::checkObject(gobj);
        if (!obj) {
            sys_unlock();
            sendReply("/pd/ports/error/" + correlationId, "Target is not a valid Pd object: " + targetId);
            return;
        }

        int numInlets = obj_ninlets(obj);
        int numOutlets = obj_noutlets(obj);

        // Build type strings: "s" = signal, "c" = control
        juce::String inletTypes;
        for (int i = 0; i < numInlets; i++) {
            inletTypes += obj_issignalinlet(obj, i) ? "s" : "c";
        }

        juce::String outletTypes;
        for (int i = 0; i < numOutlets; i++) {
            outletTypes += obj_issignaloutlet(obj, i) ? "s" : "c";
        }

        sys_unlock();

        juce::OSCMessage reply { juce::OSCAddressPattern("/pd/ports/reply/" + correlationId) };
        reply.addArgument(static_cast<int32>(numInlets));
        reply.addArgument(static_cast<int32>(numOutlets));
        reply.addArgument(inletTypes);
        reply.addArgument(outletTypes);
        sender.send(reply);
    }
    return;
}

void MCPBridge::pdConnections(const juce::String& action, const juce::OSCMessage& msg)
{
    // /pd/connections <canvasName> <correlationId>
    // Returns JSON array of all connections on the canvas.
    // Uses linetraverser + single O(n) ptr→index map. No file dump.
    // Response: /pd/connections/reply/<corrId> <jsonString>
    // JSON: { "canvas":"pd-main", "count": N, "connections": [
    //   { "srcIndex":0, "srcOut":0, "destIndex":1, "destIn":0, "srcId":"osc", "destId":"dac" }, ...
    // ]}
    if (msg.size() >= 2 && processor) {
        auto canvasName = normalizeCanvas(getArgString(msg[0]));
        auto correlationId = getArgString(msg[1]);

        sys_lock();
        t_canvas* cnv = processor->getMcp()->getCanvasBySymbol(canvasName);

        if (!cnv) {
            sys_unlock();
            sendReply("/pd/connections/error/" + correlationId, "Canvas not found: " + canvasName);
            return;
        }

        // Build ptr→index map with single O(n) walk
        std::unordered_map<t_gobj*, int> ptrToIndex;
        int idx = 0;
        for (t_gobj* y = cnv->gl_list; y; y = y->g_next) {
            ptrToIndex[y] = idx++;
        }

        // Build reverse identity map (ptr → tempId)
        auto canvasStr = canvasName.toStdString();
        std::unordered_map<t_gobj*, juce::String> ptrToId;
        if (auto const* canvasIds = processor->getMcp()->identity.findCanvas(cnv)) {
            for (auto const& [id, ptr] : *canvasIds) {
                if (ptr) ptrToId[ptr] = juce::String(id);
            }
        }

        // Walk connections with linetraverser
        auto* rootObj = new juce::DynamicObject();
        rootObj->setProperty("canvas", canvasName);

        juce::Array<juce::var> connArray;
        int connCount = 0;

        t_linetraverser t;
        linetraverser_start(&t, cnv);
        t_outconnect* oc = nullptr;
        while ((oc = linetraverser_next_nosize(&t))) {
            t_gobj* srcGobj = &t.tr_ob->ob_g;
            t_gobj* destGobj = &t.tr_ob2->ob_g;

            auto srcIt = ptrToIndex.find(srcGobj);
            auto destIt = ptrToIndex.find(destGobj);
            if (srcIt == ptrToIndex.end() || destIt == ptrToIndex.end()) continue;

            bool srcIsSig = (t.tr_outlet && t.tr_outlet->o_sym == gensym("signal"));
            bool destIsSig = (t.tr_ob2 && obj_issignalinlet(t.tr_ob2, t.tr_inno) != 0);
            juce::String rate = (srcIsSig || destIsSig) ? "sig" : "ctl";

            auto* c = new juce::DynamicObject();
            c->setProperty("srcIndex", srcIt->second);
            c->setProperty("srcOut", t.tr_outno);
            c->setProperty("destIndex", destIt->second);
            c->setProperty("destIn", t.tr_inno);
            c->setProperty("srcId", ptrToId.count(srcGobj) ? ptrToId[srcGobj] : juce::String());
            c->setProperty("destId", ptrToId.count(destGobj) ? ptrToId[destGobj] : juce::String());
            c->setProperty("rate", rate);

            connArray.add(juce::var(c));
            connCount++;
        }

        rootObj->setProperty("count", connCount);
        rootObj->setProperty("connections", connArray);

        juce::String jsonString = juce::JSON::toString(juce::var(rootObj), true);
        sys_unlock();

        juce::OSCMessage reply { juce::OSCAddressPattern("/pd/connections/reply/" + correlationId) };
        reply.addArgument(jsonString);
        sender.send(reply);
    }
    return;
}

void MCPBridge::pdDump(const juce::String& action, const juce::OSCMessage& msg)
{
    if (msg.size() >= 3) {
        auto canvasName = normalizeCanvas(getArgString(msg[0]));
        auto dumpFile = getArgString(msg[1]);
        auto dumpDir = getArgString(msg[2]);
        auto correlationId = msg.size() > 3 ? getArgString(msg[3]) : "";

        sys_lock();
        t_canvas* cnv = processor ? processor->getMcp()->getCanvasBySymbol(canvasName) : nullptr;

        if (cnv) {
            t_binbuf* b = binbuf_new();
            canvas_savetemplatesto(cnv, b, 1);
            canvas_saveto(cnv, b);
            binbuf_write(b, dumpFile.toRawUTF8(), dumpDir.toRawUTF8(), 0);
            binbuf_free(b);
        }
        sys_unlock();

        juce::String replyAddress = correlationId.isNotEmpty() ? "/pd/dumped/" + correlationId : "/pd/dumped";
        sendReply(replyAddress, dumpFile);
    }
    return;
}

namespace {
// The cables a box has (in or out), on its canvas. Pd lock held.
int mcpCordsOf(t_canvas* cnv, t_object* o)
{
    int n = 0;
    t_linetraverser t;
    linetraverser_start(&t, cnv);
    while (linetraverser_next_nosize(&t))
        if (t.tr_ob == o || t.tr_ob2 == o) ++n;
    return n;
}
} // namespace

void MCPBridge::pdLuaReload(const juce::String& action, const juce::OSCMessage& msg)
{
    // /pd/lua_reload <canvas> <corrId> <tempId>        (capability lua_reload; Source/Mcp/McpLuaReload.h)
    // PlugData's own "Reload lua object" (LuaObject.h getMenuOptions) for ONE box: `reload` to the pdluax / pdluaxjit loaders, then the box is
    // recreated from its (reloaded) script (pd::Interface::recreateTextObject's text round trip) with its cables, and its tempId follows it.
    // The box is resolved under the Pd lock on the message thread at the moment of use (never held across the hop), and must be a live pd-lua
    // object on a canvas that is on screen (else nothing is sent: reason not_lua / not_visible). The reload is an undo step of Pd's own (as the menu's).
    // Reply: /pd/lua_reload/reply/<corrId> <JSON>: {ok, reason, tempId, class, reloadSent, recreated, classReplaced, boxReplaced, cablesKept,
    // cordsBefore, cordsAfter, idKept}. ok is true only when the box was PROVEN recreated (a new Lua class, or a new box), the cables are as many
    // as before and the tempId names the new box; every other outcome carries its reason. No reply is ever "sent" for "reloaded".
    juce::ignoreUnused(action);
    auto const canvasName = msg.size() > 0 ? normalizeCanvas(getArgString(msg[0])) : juce::String();
    auto const correlationId = msg.size() > 1 ? getArgString(msg[1]) : juce::String("0");
    auto const tempId = msg.size() > 2 ? getArgString(msg[2]) : juce::String();
    auto const address = "/pd/lua_reload/reply/" + correlationId;
    auto const finish = [this, address, tempId](mcp::luareload::ReloadFacts const& f, juce::String const& cls) {
        sendReply(address, juce::String(mcp::luareload::replyJson(tempId.toStdString(), cls.toStdString(), f, mcp::luareload::verdictOf(f))));
    };

    mcp::luareload::ReloadFacts none;
    if (!processor || msg.size() < 3) return finish(none, {});
    t_canvas* cnv = processor->getMcp()->getCanvasBySymbol(canvasName);
    if (!cnv) return finish(none, {});
    none.canvasFound = true; // from here on a refusal is about the box
    if (!mcp::luareload::tempIdOk(tempId.toStdString())) return finish(none, {});

    postMessage([proc = processor, cnv, canvasName, tempId, finish]() {
        mcp::luareload::ReloadFacts f;
        f.canvasFound = !mcpCanvasGone(cnv);
        if (!f.canvasFound) return finish(f, {});
        auto* host = proc->getMcp();
        host->gui().hideInspectorParameters(cnv); // before the Pd work: the inspector may hold this very box
        juce::String className;
        {
            sys_lock();
            t_gobj* g = host->resolveStableId(canvasName, tempId);
            t_object* ob = (g && mcpGobjIsLive(cnv, g)) ? pd::Interface::checkObject(g) : nullptr;
            f.boxFound = ob != nullptr;
            if (ob) {
                className = juce::String::fromUTF8(class_getname(pd_class(&ob->ob_pd)));
                f.isPdLua = mcpIsPdLuaObject(ob);
                f.visible = cnv->gl_editor && glist_getrtext(cnv, reinterpret_cast<t_text*>(g), 0) != nullptr;
            }
            if (f.boxFound && f.isPdLua && f.visible) {
                t_class* const classBefore = pd_class(&g->g_pd);
                f.cordsBefore = mcpCordsOf(cnv, ob);
                // Reload the lua script (as the menu does), then recreate the box from its text
                for (char const* loader : { "pdluax", "pdluaxjit" })
                    if (auto* l = gensym(loader); l->s_thing) {
                        pd_typedmess(l->s_thing, gensym("reload"), 0, nullptr);
                        f.reloaderBound = true;
                    }
                bool const wasAi = host->aiIntact(g);
                char* text = nullptr;
                int len = 0;
                if (ob->te_binbuf) binbuf_gettext(ob->te_binbuf, &text, &len);
                if (text) {
                    mcp::PdOps::renameObject(cnv, g, text, static_cast<size_t>(len));
                    freebytes(text, static_cast<size_t>(len));
                    f.recreateRan = true;
                    bool still = false; // the old address may be handed back to the new box: compared as a pointer only
                    for (t_gobj* y = cnv->gl_list; y; y = y->g_next)
                        if (y == g) { still = true; break; }
                    t_gobj* const newObj = still ? g : pd::Interface::getNewest(cnv);
                    t_object* const nob = newObj ? pd::Interface::checkObject(newObj) : nullptr;
                    f.newBoxFound = nob != nullptr;
                    if (nob) {
                        f.newIsPdLua = mcpIsPdLuaObject(nob);
                        f.boxReplaced = newObj != g;
                        f.classReplaced = pd_class(&newObj->g_pd) != classBefore;
                        f.cordsAfter = mcpCordsOf(cnv, nob);
                        auto const rebound = host->identity.bind(cnv, tempId.toStdString(), newObj);
                        if (rebound == mcp::IdentityService::BindResult::Same)
                            host->identity.bumpVersion(cnv); // the recreation itself is an identity change
                        if (wasAi && rebound != mcp::IdentityService::BindResult::Refused)
                            host->identity.setOriginAi(newObj, McpHost::editStamp(newObj)); // a reload is no edit: the AI's own box stays its own
                        f.idKept = rebound != mcp::IdentityService::BindResult::Refused && host->resolveStableId(canvasName, tempId) == newObj;
                    }
                }
            }
            sys_unlock();
        }
        host->synchroniseCanvases();
        host->gui().repaintView(cnv);
        finish(f, className);
    });
}
