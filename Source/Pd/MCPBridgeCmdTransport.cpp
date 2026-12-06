/*
 // Copyright (c) 2026 PlugData MCP Team
 // For information on usage and redistribution, and for a DISCLAIMER OF ALL
 // WARRANTIES, see the file, "LICENSE.txt," in this distribution.
*/

// Bridge commands: transport clock, sequencer, morph and the bridge handshake (Plan 3 P3.3): handlers moved unchanged out of the handle<Domain>Domain functions.

#include "MCPBridgeCmdCommon.h"

// ─── Native sequencer helpers ────────────────────────────────────────────

static bool isPureDrumName(const juce::String& name)
{
    auto const lower = name.toLowerCase();
    static const char* const names[] = {
        "kick", "bd", "snare", "sd", "hh", "hat", "hihat", "openhat", "closedhat",
        "clap", "cp", "tom", "rim", "shaker", "cowbell", "cymbal", "crash", "ride", "perc"
    };
    for (auto const* nm : names) if (lower == nm) return true;
    return false;
}

static bool isBangTrack(const juce::String& name)
{
    if (!isPureDrumName(name)) return false;
    if (name.contains("_") || name.containsIgnoreCase("gate") || name.containsIgnoreCase("freq")
        || name.containsIgnoreCase("pitch") || name.containsIgnoreCase("cut")) return false;
    return true;
}

// Sample-accurate transport clock. Position derives from a running sample
// counter (advanced in audioTick()), so bar/beat/step and the next downbeat
// are exact — no Date.now()/wall-clock drift.
void MCPBridge::transportSetBpm(const juce::String& action, const juce::OSCMessage& msg)
{
    if (msg.size() >= 1) {
        double bpm = getArgFloat(msg[0]);
        if (bpm < 1.0) bpm = 1.0;
        if (bpm > 400.0) bpm = 400.0;
        double const sampleRate = (processor && processor->getSampleRate() > 0.0) ? processor->getSampleRate() : 44100.0;
        double const oldBpm = transport.bpm.load(std::memory_order_relaxed);
        double const samplesPerBeat = sampleRate * 60.0 / oldBpm;
        int64_t const counter = transport.sampleCounter.load(std::memory_order_relaxed);
        int64_t const anchorSample = transport.anchorSample.load(std::memory_order_relaxed);
        double const anchorBeat = transport.anchorBeat.load(std::memory_order_relaxed);
        // Anchor current position so a tempo change preserves the beat position.
        double const curBeat = samplesPerBeat > 0.0 ? anchorBeat + (double)(counter - anchorSample) / samplesPerBeat : anchorBeat;
        transport.anchorBeat.store(curBeat, std::memory_order_relaxed);
        transport.anchorSample.store(counter, std::memory_order_relaxed);
        transport.bpm.store((float)bpm, std::memory_order_relaxed);
    }
    return;
}

void MCPBridge::transportSetSubdivision(const juce::String& action, const juce::OSCMessage& msg)
{
    if (msg.size() >= 1) {
        int sub = (int)getArgFloat(msg[0]);
        if (sub < 1) sub = 1;
        if (sub > 64) sub = 64;
        transport.subdivision.store(sub, std::memory_order_relaxed);
    }
    return;
}

void MCPBridge::transportSetMode(const juce::String& action, const juce::OSCMessage& msg)
{
    if (msg.size() >= 1) {
        juce::String const mode = getArgString(msg[0]);
        transport.modeClock.store(mode == "clock", std::memory_order_relaxed);
    }
    return;
}

void MCPBridge::transportStart(const juce::String& action, const juce::OSCMessage& msg)
{
    transport.running.store(true, std::memory_order_relaxed);
    return;
}

void MCPBridge::transportPause(const juce::String& action, const juce::OSCMessage& msg)
{
    transport.running.store(false, std::memory_order_relaxed);
    return;
}

void MCPBridge::transportStatus(const juce::String& action, const juce::OSCMessage& msg)
{
    auto const correlationId = msg.size() > 0 ? getArgString(msg[0]) : "0";
    double const sampleRate = (processor && processor->getSampleRate() > 0.0) ? processor->getSampleRate() : 44100.0;
    double const bpm = transport.bpm.load(std::memory_order_relaxed);
    int const subdivision = transport.subdivision.load(std::memory_order_relaxed);
    int const beatsPerBar = transport.beatsPerBar.load(std::memory_order_relaxed);
    bool const running = transport.running.load(std::memory_order_relaxed);
    bool const modeClock = transport.modeClock.load(std::memory_order_relaxed);
    int64_t const counter = transport.sampleCounter.load(std::memory_order_relaxed);
    int64_t const anchorSample = transport.anchorSample.load(std::memory_order_relaxed);
    double const anchorBeat = transport.anchorBeat.load(std::memory_order_relaxed);

    double const samplesPerBeat = sampleRate * 60.0 / bpm;
    double const totalBeats = samplesPerBeat > 0.0 ? anchorBeat + (double)(counter - anchorSample) / samplesPerBeat : anchorBeat;
    double const barD = std::floor(totalBeats / beatsPerBar);
    int const bar = (int)barD;
    int const beatInBar = (int)std::floor(totalBeats) - bar * beatsPerBar;
    int const stepInBeat = (int)std::floor((totalBeats - std::floor(totalBeats)) * subdivision);
    int const stepsPerBar = beatsPerBar * subdivision;
    int const stepInBar = ((int)std::floor(totalBeats * subdivision)) % stepsPerBar;

    double const nextBarBeat = (barD + 1.0) * beatsPerBar;
    int64_t const samplesToNextBar = (int64_t)((nextBarBeat - totalBeats) * samplesPerBeat);

    juce::OSCMessage reply { juce::OSCAddressPattern("/transport/status/" + correlationId) };
    reply.addArgument((float)bpm);
    reply.addArgument(subdivision);
    reply.addArgument(beatsPerBar);
    reply.addArgument(bar);
    reply.addArgument(beatInBar);
    reply.addArgument(stepInBeat);
    reply.addArgument(stepInBar);
    reply.addArgument((float)samplesToNextBar);
    reply.addArgument((float)sampleRate);
    reply.addArgument(running ? 1 : 0);
    reply.addArgument(modeClock ? juce::String("clock") : juce::String("free"));
    sender.send(reply);
    return;
}

    // /seq/start <jobId> <corrId> <json>
    // /seq/stop  <jobId>
void MCPBridge::seqStart(const juce::String& action, const juce::OSCMessage& msg)
{
    auto const jobId = msg.size() > 0 ? getArgString(msg[0]) : juce::String();
    auto const correlationId = msg.size() > 1 ? getArgString(msg[1]) : "0";
    auto const jsonStr = msg.size() > 2 ? getArgString(msg[2]) : juce::String();
    juce::String const replyAddr = "/seq/start/reply/" + correlationId;

    if (jobId.isEmpty() || jsonStr.isEmpty()) { sendReply(replyAddr, 0.0f); return; }

    juce::var const parsed = juce::JSON::parse(jsonStr);
    if (parsed.isVoid()) { sendReply(replyAddr, 0.0f); return; }

    SeqJob job;
    job.jobId = jobId;
    job.bpm = varToFloat(parsed.getProperty("bpm", 120.0), 120.0f);
    job.subdivision = varToInt(parsed.getProperty("subdivision", 4.0), 4);
    job.swing = varToFloat(parsed.getProperty("swing", 0.0), 0.0f);
    job.syncToClock = varToBool(parsed.getProperty("syncToClock", true), true);
    job.drift = varToFloat(parsed.getProperty("drift", 0.0), 0.0f);
    job.nextStepSample = -1;  // sentinel: anchor to current position on first tick
    job.jobSampleCounter = 0;
    job.stepIndex = 0;
    job.active = true;

    if (auto* tracksObj = parsed.getProperty("tracks", juce::var()).getDynamicObject()) {
        int maxLen = 0;
        for (auto const& kv : tracksObj->getProperties()) {
            juce::String const name = kv.name.toString();
            SeqTrack track;
            track.name = name;
            track.isBang = isBangTrack(name);
            if (auto* arr = kv.value.getArray()) {
                for (auto const& stepVar : *arr) {
                    if (stepVar.isBool()) track.steps.push_back(stepVar.toString().equalsIgnoreCase("true") ? 1.0f : 0.0f);
                    else track.steps.push_back(varToFloat(stepVar, 0.0f));
                }
            }
            maxLen = std::max(maxLen, (int)track.steps.size());
            job.tracks.push_back(track);
        }
        job.patternLength = maxLen;
    }

    if (job.patternLength <= 0 || job.tracks.empty()) { sendReply(replyAddr, 0.0f); return; }

    // P3.4 S6: the receive symbols are made here, under the Pd lock (gensym is not thread-safe), so the audio
    // thread only follows pointers.
    if (!processor) { sendReply(replyAddr, 0.0f); return; }
    processor->setThis();
    sys_lock();
    for (auto& track : job.tracks)
        track.sym = gensym(track.name.toRawUTF8());
    sys_unlock();

    {
        juce::ScopedLock sl(seqLock);
        bool replaced = false;
        for (auto& existing : seqJobs) {
            if (existing.jobId == jobId) {
                existing.active = false;
                existing = job;
                replaced = true;
                break;
            }
        }
        if (!replaced)
            seqJobs.push_back(job);
    }
    sendReply(replyAddr, 1.0f); // P3.4 S6: after the lock (it was sent while holding seqLock)
    return;
}

void MCPBridge::seqStop(const juce::String& action, const juce::OSCMessage& msg)
{
    auto const jobId = msg.size() > 0 ? getArgString(msg[0]) : juce::String();
    juce::ScopedLock sl(seqLock);
    for (auto& job : seqJobs)
        if (job.jobId == jobId || jobId.isEmpty())
            job.active = false;
    if (jobId.isEmpty()) seqJobs.clear();
    return;
}

void MCPBridge::handleBridgeDomain(const juce::String& bridgeAction, const juce::OSCMessage& msg)
{
    if (bridgeAction == "connect") {
        if (msg.size() >= 2) {
            auto ip = getArgString(msg[0]);
            int port = static_cast<int>(getArgFloat(msg[1]));
            // Report F6: never redirect replies/telemetry off this machine.
            if (!mcp::safety::isLoopbackHost(ip.toStdString())) {
                if (processor)
                    processor->logError("MCP bridge: refused /bridge/connect to non-loopback host " + ip);
                return;
            }
            auto const host = (ip.isEmpty() || ip == "localhost" || ip == "::1") ? juce::String("127.0.0.1") : ip;
            if (port > 0 && port < 65536 && (host != senderHost || port != senderPort)) {
                sender.disconnect();
                sender.connect(host, port);
                senderHost = host;
                senderPort = port;
            }
        }
        sendReply("/bridge/connect/ack", "127.0.0.1");
    } else if (bridgeAction == "capabilities") {
        juce::OSCMessage reply { juce::OSCAddressPattern("/bridge/capabilities/reply") };
        reply.addArgument(juce::String("11.18"));
        for (auto const& cap : capabilityList())
            reply.addArgument(juce::String(cap));
        reply.addArgument(juce::String("boot:" + bootToken));
        sender.send(reply);
    }
}

std::vector<std::string> MCPBridge::capabilityList() const
{
    std::vector<std::string> caps {
        "create_batch",
        "delete_batch",
        "connect_batch",
        "disconnect_batch",
        "ping",
        "clear",
        "dump",
        "load",
        "param",
        "param_symbol",
        "param_list",
        "obj_set",
        "obj_set_batch",
        "obj_get",
        "obj_get_batch",
        "param_get",
        "params",
        "param_set_name",
        // Rewrite a text object's label without recreating it (live set + truthful number)
        "obj_relabel",
        "trigger",
        "telemetry",
        "array_io",
        "morph",
        "array_stats",
        "get_mappings",
        "move_batch_id",
        "meter",
        "meter_query",
        "meter_master",
        "meter_arm",
        "meter_control",
        "meter_spectral_arm",
        // P11 V1: /meter/arm and /meter/arm_spectral answer a window generation id (arg 0); a read naming another id
        // is refused on /meter/<read|read_spectral>/error/<corrId> ("stale_gen ..."); /meter/read arg 15 and the
        // spectral JSON `gen` name the window read
        "meter_window_gen",
        // V1 AC taps: /meter/read args 17-20, /meter/result, /meter/master and /meter/query args 4-7 (acRmsDb, acPeakDb,
        // dcDb, tone), the armed trace's levels[] and the spectral result JSON carry the AC level after a DC
        // blocker: a DC drone has a loud peak and no tone. tone is 0/1, except the one-block snapshots /meter/master
        // and /meter/query: 1 tone, 0 no sound, -1 unknown (a bass the block cannot see; use the armed read)
        "meter_ac",
        // Truth slice 2: ONE sound verdict per read, from the bridge (MCPBridgeSoundVerdict.h): /meter/read arg 21 and
        // /meter/result arg 8 (JSON), and a "sound" object in the armed trace's levels[], the spectral result and the
        // read_spectral JSON: verdict audible/silent/dc_only/unmeasured, levelDb (the level that decided), tap, tone,
        // quiet, rawPeakDb, acRmsDb, acPeakDb, dcDb, dcShare, dcFact, nearFullScale, reason; the final tap's floor too
        "meter_verdict",
        // V1 read-only facts (MCPBridgeCmdFacts.cpp): /pd/inlet_values, /pd/wire_activity, /pd/audio_device,
        // /pd/broken, /pd/console_history; census rows carry switchedOn/blockSize/sampleRate (containers) and
        // broken/brokenInside; /pd/diagnose carries switchedOn and dac_channels_missing
        "inlet_values",
        "wire_activity",
        "audio_device",
        "broken_objects",
        "console_history",
        "container_switch",
        "dac_channels",
        "meter_trace",
        // T2b: /meter/trace ... arm <windowMs> [focus] / read: the trace of a window's peaks (a triggered voice)
        "meter_trace_armed",
        // T2b: /pd/error carries the tempId of the object that raised the line, as a second argument
        "console_object",
        "array_bulk",
        "census",
        "typeof",
        "ports",
        "identity_snapshot",
        "identity_version",
        // PRD Phase 2 §2.6: the bridge mints readable tempIds natively
        // (census auto-adopt). TS is a read-only mirror on bridges that
        // advertise this; legacy bridges keep the TS adoption path.
        "auto_adopt",
        // PRD Phase 3 §2.6: C++-native save/load with identity sidecar —
        // tempIds travel with the file and are re-registered by the engine.
        "save_patch",
        "load_patch",
        // P11.2 V10/V12: load_patch checks the file before it clears and answers arg2 {canvasFound, fileObjects,
        // created, failedCreates, sidecar}; save_patch answers arg2 {rebound, idsSaved, tab}; save_content arg1 its hash
        "load_patch_report",
        // P11.4 V19: /pd/bound <corrId> <name...>: who listens on each name (canvases, subpatches, abstractions,
        // clone instances), receivers counted, pd-<name> canvases and bridge probes as `other`
        "bound",
        // P11.5 V24: /pd/list_tabs rows carry `ns` (the tab's receiver token, C++), nsCollided, nsFromSidecar
        "tab_token",
        // P11.5 V26: /pd/selection_get <corrId> [canvas]: the live editor selection {canvasKey, ids, classes, count}
        "selection_get",
        // PRD Phase 3 §2.5: multi-tab — open in new tab + enumerate tabs
        "open_patch",
        "list_tabs",
        "focus_tab",
        "close_tab",
        // PRD diagnostic layer: the graph X-ray
        "diagnose",
        // PRD 1.2: CPU/DSP cost introspection (live load + weighted census)
        "perf",
        // PRD GOP Module v2 Phase A: atomic parent-canvas swap for TS-generated
        // MERDA abstractions (single delete+create+rewire under one DSP update)
        "encapsulate_gop",
        // PRD GOP Module v2 Phase B: font measurement for pixel-perfect GOP layout
        "measure_text",
        // PRD layout-v2 Phase A: read-only layout facts (C++ truth of layout)
        "bounds",
        "collisions",
        "clusters",
        "wire_occlusions",
        // PRD layout-v2 Phase B1/B2: native writers on the zero-drop move path
        "deoverlap",
        "layout_guard",
        "compose",
        "flow",
        // PRD Multimodal Studio: the moodboard rail — one query returns the whole
        // multimodal brief (images + ink + notes + voice takes + selection).
        "moodboard",
        "pillars",
        "connections",
        "zoom_to_fit",
        "spectral",
        "batch_atomic",
        "batch-facts",
        "batch-dedup",
        "preflight-guards",
        "transport",
        "seq",
        // Canvas screenshot 2192 LLM vision: render Canvas to PNG temp file, MCP returns ImageContent
        "screenshot_canvas",
        // PRD 1.4: native GEM render-window capture (no patch objects)
        "gem_capture",
        // PRD 1.5: programmatic GUI selection by tempId (highlight)
        "select",
        // PRD overlay: per-object AI state markers drawn on the canvas
        // C++ Ground Truth Documentation & Native Dialogs
        "doc_get",
        "doc_search",
        "doc_dump",
        "library_info",
        "ui_open_reference",
        "ui_open_help",
        "viewport",
        "ai_overlay",
        // PRD overlay: ghost/preview of proposed (uncommitted) changes
        "ai_ghost",
        // PRD overlay: short in-place AI annotations (explain on the patch)
        "ai_annotate",
        // Fork night B (McpTagBook.h): /pd/ai_annotate takes a 4th arg, the mode: replace (default) | replace_ai (her notes stay)
        // | merge (keyed by "key" or target; an item without text removes; her notes never touched); items may carry greyAfterMs
        "ai_annotate_merge",
        // Fork night B: `/meter/read <corrId> <gen> tag <canvas> <tempId>`: the measurement writes its own tag on that box (arg 22)
        "measure_tag",
        // ai.ear (night item 8): /meter/ear <corrId> [listenMs] answers eight octave band levels of the final output (JSON), and
        // a widget bound to `ai-ear` hears `bands <frame> <peakDb> <rmsDb> <b1..b8>` at most 10 times a second
        "ear_bands",
        // PRD overlay: titled regions grouping objects (structure at a glance)
        "ai_region",
        // Cinematic Viewport HUD & Subtitle overlay for video/tutorial capture
        "ai_hud",
        // Native & AI overlay control: query and set overlay flags from MCP
        "overlays_control",
        // Labeled screenshots: GUI-widget name chips painted on the bitmap only
        "screenshot_labels",
        // Offline faster-than-realtime render to WAV (background DSP bake)
        "render",
        // An address the bridge has no verb for is answered with /bridge/unknown_verb [address, domain, verb]
        "unknown_verb_reply",
        // P3.5: per-canvas identity_version, snapshot canvasKey/canvasVersion, rename_id error, sidecar v2.
        "identity_v2",
        // P5.1 sink floor S1: /pd/limiter <corrId> answers whether PlugData's master limiter runs (read-only)
        "limiter",
        // P6.2 UF: /pd/undo_peek <canvas> <corrId> reads the undo queue (depth, redo, the newest step names), read-only
        "undo_peek",
        // MIDI device awareness: /pd/midi_devices <corrId> lists MIDI inputs/outputs and which PlugData has on, read-only
        "midi_devices",
        // P12c: /pd/approval_show|clear <corrId> ..., the canvas approval chips (answer: event /pd/approval/answer)
        "approval_ui",
        // Alphi drop 1: /pd/alphi_say <json {text, kind, state, turn, ttlMs}>, what Alphi says (no reply, display only)
        "alphi_say",
        // Costume night (2026-11-29): /pd/alphi_say's JSON may carry `role` (co-writer|performer|doctor|builder|sound-designer|none;
        // unknown -> none); the robot wears that role's item and the strip names a change once (McpAlphiCostume.h)
        "alphi_say_role",
        // P12a: /pd/flow_mode_get|off (the switch lives in C++; no verb turns it on: the artist clicks Alphi) and /pd/ownership (A2)
        "flow_mode",
        "ownership",
        // Truth slice 3: the armed trace's `stopFacts` (MCPBridgeStopWalk.h / MCPBridgeStopFacts.cpp: where the
        // measured walk from the speakers ends, live ends, per-row facts; chokePoint = nearestStop.tempId, reason =
        // its kind code)
        "trace_stop_facts",
        // /pd/inlet_values: `last` per inlet {selector, atoms, seq, by, via} (pure-data/0005) and the optional
        // `signalWindowMs <ms>` window ({mean, min, max, blocks, feeders} on signal-connected inlets)
        "inlet_last",
        // /pd/obj_set_batch results: delivered / console / readBack {value, source, reason}
        "set_delivery",
        // /pd/send_checked <canvas> <corrId> <name> <argc> <atoms...>: receivers, delivered, console, refused
        "send_checked",
        // Proof3 3c (MCPBridgeWidgetAsk.h): the Pd name `ai-ask` is bound while the bridge serves; a widget's
        // `ai-ask <widget> <rev>` / `ai-ask hello <widget>` arrives as the event /pd/widget_ask
        // <ask|hello> <canvas> <widget> <rev> (no free text; at most one ask per widget per 2 s)
        "widget_ask",
        // The pill's QUICK / DEEP chip: the server pushes its sticky lane as /chat/lane <deep|quick>; the chip's click
        // is sent back as the lane word on /pd/ui/prompt (the words the artist can type), so chip and word agree.
        "pill_lane",
        // The toy box (Source/Mcp/McpToyBox.h): the server sends its spell cards as /chat/cards <json>; the Copilot panel shows them as one row,
        // a card dragged onto a widget is the thing drag's `spell` (source 70b0c5), onto a selection the pill's `chips [{"kind":"spell",...}]`.
        "toy_box",
        // Thread phase 2, live widget history (Source/Mcp/McpWidgetState.h): a receiver on each ai.* widget's state name; the server's
        // `/chat/widget_watch on` switches it on, then a widget quiet for 1 s with a new rev is one /pd/widget_ask event of kind `state`
        // (<state> main <widget> <rev>). Also: ai.midi's send carries its source on /pd/ui/prompt (see MCPBridge::sendMidiTakePrompt).
        "widget_state",
        // ai_widget plan phase 3: /pd/widget_call <corrId> <widget> <paddr|-> <argc> <atoms...> reads and proposes on ONE ai.* widget in one call:
        // a collector bound to the widget's state name for the length of the call (MCPBridgeWidgetCall.h, the core: Source/Mcp/McpWidgetCall.h),
        // the atoms sent to its in-name the way send_checked sends. The first word is dump, ghost, ghostname or unghost (a floor in C++).
        // Reply /pd/widget_call/reply/<corrId> { widget, listeners, sets:[{rev, at, frames}], truncated, unended[, refused][, error] }.
        "widget_call",
        // ai_widget plan phase 3: a widget's `ai-event <widget> <rev> <paddr> use|no|back|another` (what the artist did with a proposal) arrives as the event
        // /pd/widget_ask <use|no|back|another> <canvas> <widget> <rev> <paddr> (MCPBridgeWidgetEvent.h; at most one per widget, instance and word per 500 ms).
        "widget_event",
        // Night 2026-12-03: /pd/lua_reload <canvas> <corrId> <tempId>: PlugData's own "Reload lua object" for ONE pd-lua box (reload to the loaders,
        // the box recreated from its script, cables and tempId kept). Reply /pd/lua_reload/reply/<corrId> <JSON>, ok only when the recreation is proven
        // (Source/Mcp/McpLuaReload.h; docs/mcp-bridge/NIGHT-1203-WIRE.md).
        "lua_reload",
        // 2026-12-06 (widget x-ray, C1): /pd/lua_layers <corrId> <tempId> [canvas]: what the host holds of ONE pd-lua box's drawing (commands of the last finished
        // frame per layer, draw order, age, a half frame that never ended, whether a view shows the box). Reply /pd/lua_layers/reply/<corrId> <JSON>
        // (Source/Mcp/McpLuaLayers.h; LuaObject.h MCP-CARRIED(lua-xray)).
        "lua_layers",
    };
    // P4.1 S2: the v2 listener is up (TCP 127.0.0.1, port and token in the discovery file).
    if (v2Server.running())
        caps.push_back("protocol_v2");
    return caps;
}

void MCPBridge::handleMorphDomain(const juce::String& morphAction, const juce::OSCMessage& msg)
{
    if (morphAction == "run" && msg.size() >= 5) {
        auto correlationId = getArgString(msg[0]);
        int durationMs = static_cast<int>(getArgFloat(msg[1]));
        int steps = static_cast<int>(getArgFloat(msg[2]));
        int paramCount = static_cast<int>(getArgFloat(msg[3]));

        if (steps <= 0) steps = 20;
        int interval = std::max(1, durationMs / steps);

        MorphJob job;
        job.correlationId = correlationId;
        job.totalSteps = steps;
        job.currentStep = 0;
        job.intervalMs = interval;

        int cursor = 4;
        for (int i = 0; i < paramCount && cursor + 2 < msg.size(); i++) {
            MorphParam p;
            p.name = getArgString(msg[cursor++]);
            p.from = getArgFloat(msg[cursor++]);
            p.to = getArgFloat(msg[cursor++]);
            job.params.push_back(p);
        }

        {
            const juce::ScopedLock sl(morphLock);
            morphJobs.push_back(job);
        }

        if (!isTimerRunning()) {
            startTimer(15);
        }
    }
}
