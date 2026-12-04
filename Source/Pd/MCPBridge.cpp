/*
 // Copyright (c) 2026 PlugData MCP Team
 // For information on usage and redistribution, and for a DISCLAIMER OF ALL
 // WARRANTIES, see the file, "LICENSE.txt," in this distribution.
*/

#include <cmath>
#include "MCPBridgeCmdCommon.h"
#include "MCPBridgeTraceTaps.h"
#include "MCPBridgeWidgetAsk.h" // proof3 3c: the ai-ask receiver
#include "MCPBridgeWidgetFocus.h" // the widget chip -> selection pill shortcut
#include "Mcp/McpRtGuard.h"
#include "Mcp/McpAudit.h"
#include "Mcp/McpCeilingPlayer.h" // P9 round 1: playVoiceTake's own callback is clamped
#include <juce_cryptography/juce_cryptography.h> // SHA-256 of the .pd in the identity sidecar (P3.5 S7)
#include <map>
extern "C" {
#include <m_imp.h> // SYMTABHASHSIZE (P3.4 S7 symbol count)
}


void MCPBridge::mcpCtrlCapture(t_symbol* selector, int argc, t_atom* argv)
{
    if (controlWindow) controlWindow->record(selector, argc, argv);
}

// ── Proof3 3c: the ai-ask receiver (MCPBridgeWidgetAsk.h) ──────────────────────────────────────────────────────────
void MCPBridge::bindWidgetAsk()
{
    if (!processor || !widgetAsk || widgetAsk->receiver) return;
    {
        McpHost::PdLockScope const lock(*processor);
        ensureMcpAskReceiverClass();
        auto* rec = reinterpret_cast<McpAskReceiver*>(pd_new(mcpAskReceiverClass));
        rec->sym = gensym("ai-ask");
        rec->queue = &widgetAsk->queue;
        pd_bind(&rec->obj.ob_pd, rec->sym);
        widgetAsk->receiver = rec;
        // The artist's answers to a proposal (capability widget_event): `ai-event <widget> <rev> <paddr> use|no|back`.
        widgetAsk->eventReceiver = mcpBindEventReceiver(widgetAsk->events);
        // Fork night C: a widget's thing to drag (`ai-drag start|took ...`, MCPBridgeThingDrag.h).
        widgetAsk->drag.receiver = mcpBindDragReceiver(widgetAsk->drag.queue);
        // Live widget history: a state receiver for each fixed widget (capability widget_state), and again for every named looper held
        // from before a stop (it says hello once, at load: it would not be heard of again). Silent until the server switches the watch on.
        for (char const* widget : mcp::kWidgetStateFixed)
            bindWidgetStateLocked(widget);
        for (int slot = 0; slot < mcp::kWidgetStateSlots; ++slot)
            if (char const* held = widgetAsk->states.nameAt(slot))
                bindWidgetStateLocked(held);
    }
    widgetAsk->pump.startTimer(McpWidgetAskState::kPumpMs);
}

void MCPBridge::unbindWidgetAsk()
{
    if (!widgetAsk) return;
    widgetAsk->pump.stopTimer();
    if (processor) { // ai.ear: no pump, no ears (the audio thread stops its filters at the next block)
        auto& session = processor->getMcp()->session;
        session.earServerUntilMs.store(0, std::memory_order_release);
        session.ear.setEnabled(false);
        earWidgetBound.store(false, std::memory_order_relaxed);
    }
    if (!processor) return;
    McpHost::PdLockScope const lock(*processor);
    // The state receivers go first and whatever the ask receiver is: they are bound to Pd names too, and a state receiver left bound
    // would keep its book pointer past the bridge.
    for (auto*& rec : widgetAsk->stateReceivers) {
        if (!rec) continue;
        pd_free(reinterpret_cast<t_pd*>(rec)); // unbinds (mcpStateReceiverFree)
        rec = nullptr;
    }
    widgetAsk->states.rewind(); // the watch is off and what was noted is forgotten (the names stay): serving again starts from the server's next `on`
    if (widgetAsk->eventReceiver) {
        pd_free(reinterpret_cast<t_pd*>(widgetAsk->eventReceiver)); // unbinds (mcpEventReceiverFree)
        widgetAsk->eventReceiver = nullptr;
    }
    if (widgetAsk->drag.receiver) {
        pd_free(reinterpret_cast<t_pd*>(widgetAsk->drag.receiver)); // unbinds (mcpDragReceiverFree)
        widgetAsk->drag.receiver = nullptr;
    }
    if (widgetAsk->receiver) {
        pd_free(reinterpret_cast<t_pd*>(widgetAsk->receiver)); // unbinds (mcpAskReceiverFree)
        widgetAsk->receiver = nullptr;
    }
}

// Caller holds the Pd lock. A widget that already has a slot keeps its receiver; a name that gets none (not a watched widget) binds
// nothing; a named looper beyond the cap takes the slot of the one idle longest (its receiver is freed first). Nothing is bound while
// the bridge does not serve (no ask receiver): unbindWidgetAsk frees the state receivers on that same condition.
void MCPBridge::bindWidgetStateLocked(char const* widget)
{
    if (!widgetAsk || !widgetAsk->receiver) return;
    bool evicted = false;
    int const slot = widgetAsk->states.claim(widget, mcpStateNowMs(), &evicted);
    if (slot < 0) return;
    if (evicted && widgetAsk->stateReceivers[slot]) {
        pd_free(reinterpret_cast<t_pd*>(widgetAsk->stateReceivers[slot])); // unbinds (mcpStateReceiverFree)
        widgetAsk->stateReceivers[slot] = nullptr;
    }
    if (widgetAsk->stateReceivers[slot]) return;
    widgetAsk->stateReceivers[slot] = mcpBindStateReceiver(widgetAsk->states, slot, widget);
}

void MCPBridge::setWidgetStateWatch(bool on)
{
    if (widgetAsk) widgetAsk->states.setWatching(on);
}

bool MCPBridge::widgetStateWatching() const
{
    return widgetAsk && widgetAsk->states.watching();
}

bool MCPBridge::widgetAskBound() const
{
    return widgetAsk && widgetAsk->receiver != nullptr;
}

bool MCPBridge::focusWidgetPill(std::string const& widget, std::uint64_t ptr, mcp::PillDock const& dock)
{
    if (!processor || !widgetAsk || ptr == 0) return false;
    std::vector<McpFocusLink> chain;
    {
        McpHost::PdLockScope const lock(*processor);
        chain = mcpWidgetFocusChainLocked(ptr, kFocusWalkBudget);
    }
    mcp::WidgetPillTarget target;
    target.widget = widget;
    target.luaPtr = ptr;
    target.dock = dock;
    // Innermost first: the canvas that holds the widget shows it when the artist opened it; else the box that holds that canvas on the
    // canvas the artist sees. The links are only compared with what the views hold (a box may be gone by now).
    for (auto const& link : chain) {
        bool const took = widgetAsk->focusSinkForTests ? widgetAsk->focusSinkForTests(link.cnv, link.box, target)
                                                       : processor->getMcp()->gui().focusWidgetPill(link.cnv, link.box, target);
        if (!took) continue;
        McpHost::PdLockScope const lock(*processor);
        mcpTellWidgetLocked(widget.c_str(), "focused", ptr);
        return true;
    }
    return false;
}

mcp::WidgetPillTarget MCPBridge::widgetTargetOfBox(t_gobj* box)
{
    if (!processor) return {};
    McpHost::PdLockScope const lock(*processor);
    return mcpWidgetTargetOfBoxLocked(box);
}

bool MCPBridge::askWidget(mcp::WidgetPillTarget const& target)
{
    if (!processor || !target.valid()) return false;
    McpHost::PdLockScope const lock(*processor);
    return mcpTellWidgetLocked(target.widget.c_str(), "ask", target.luaPtr);
}

void MCPBridge::setWidgetFocusSinkForTests(std::function<bool(t_canvas*, t_gobj*, mcp::WidgetPillTarget const&)> sink)
{
    if (widgetAsk) widgetAsk->focusSinkForTests = std::move(sink);
}

void MCPBridge::setWidgetFocusMouseHeldForTests(std::function<bool()> held)
{
    if (widgetAsk) widgetAsk->mouseHeldForTests = std::move(held);
}

void MCPBridge::pumpEar()
{
    if (!processor) return;
    auto const now = mcpAskNowMs(); // steady: a wall-clock step never stops the ears
    if (now - earLastPumpMs < mcp::ear::kWindowMs && now >= earLastPumpMs) return; // calm: never faster than the frames come
    earLastPumpMs = now;
    auto& session = processor->getMcp()->session;
    using Who = mcp::ear::EarBands::Who;
    // The server's listen time: its own flag, off once the time ran out (read again after: a /meter/ear meanwhile wins).
    if (session.ear.wants(Who::server) && now >= session.earServerUntilMs.load(std::memory_order_acquire)) {
        session.ear.want(Who::server, false);
        if (now < session.earServerUntilMs.load(std::memory_order_acquire))
            session.ear.want(Who::server, true);
    }
    // Is a widget listening on `ai-ear`? Never WAIT for the Pd lock here (this runs every 100 ms on the message thread while the
    // bridge serves, also when nobody listens): a busy lock skips this tick and the next one asks again.
    if (!processor->audioLock.tryEnter()) return;
    {
        McpHost::PdLockScope const lock(*processor); // recursive: the audio lock is already ours, sets the instance
        t_symbol* const name = gensym("ai-ear");
        bool const bound = name && name->s_thing;
        earWidgetBound.store(bound, std::memory_order_relaxed);
        session.ear.want(Who::widget, bound);
        mcp::ear::Frame frame;
        bool const fresh = bound && session.ear.latest(frame)
            && mcp::ear::ageMs(frame.atMs, juce::Time::getMillisecondCounter()) <= mcp::ear::kFreshMs; // never an old frame as if live
        if (fresh && frame.number != earLastSentFrame) {
            earLastSentFrame = frame.number;
            auto const values = mcp::ear::widgetAtoms(frame);
            std::array<t_atom, mcp::ear::kWidgetAtoms> atoms {};
            for (std::size_t i = 0; i < values.size(); ++i)
                SETFLOAT(&atoms[i], values[i]);
            pd_typedmess(name->s_thing, gensym("bands"), static_cast<int>(atoms.size()), atoms.data());
        }
    }
    processor->audioLock.exit();
}

void MCPBridge::pumpWidgetAsks()
{
    if (!widgetAsk) return;
    pumpEar(); // ai.ear: Alphi's ears (at most every 100 ms)
    pumpThingDrags(); // fork night C: a widget's thing to drag goes to the GUI first (her hand is waiting)
    std::vector<mcp::WidgetAskEvent> events;
    mcp::WidgetAskEvent e;
    // A focus is not an event for the server: the newest one is kept and carried out below (once the mouse button is up).
    while (widgetAsk->queue.pop(e)) {
        if (e.kind != mcp::WidgetAskKind::Focus) {
            events.push_back(e);
            continue;
        }
        auto& pending = widgetAsk->pendingFocus;
        pending.active = true;
        pending.widget = e.widget;
        pending.ptr = e.ptr;
        pending.sinceMs = mcpAskNowMs();
        pending.dock = e.dock;
    }
    if (widgetAsk->pendingFocus.active) {
        auto& pending = widgetAsk->pendingFocus;
        bool const waited = mcpAskNowMs() - pending.sinceMs >= McpWidgetAskState::kFocusWaitMs;
        bool const held = widgetAsk->mouseHeldForTests ? widgetAsk->mouseHeldForTests() : juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown();
        if (waited) {
            pending = {}; // the button is still down after all that time: the widget asks at once (it heard no `focused`)
        } else if (!held) {
            auto const widget = pending.widget;
            auto const ptr = pending.ptr;
            auto const dock = pending.dock;
            pending = {};
            focusWidgetPill(widget, ptr, dock);
        }
    }
    if (!events.empty()) {
        // One lock and ONE walk of the open patches for every distinct widget of this tick (a hello burst at load).
        std::vector<std::string> widgets;
        for (auto const& ev : events)
            if (std::find(widgets.begin(), widgets.end(), ev.widget) == widgets.end()) widgets.emplace_back(ev.widget);
        auto const canvases = processor ? mcpWidgetAskCanvases(*processor, widgets)
                                        : std::vector<juce::String>(widgets.size(), juce::String("main"));
        // A named looper (ai.loop_<name>) says hello when it loads: from then on its state name is watched too (live widget history).
        if (processor) {
            std::vector<std::string> loopers;
            for (auto const& ev : events)
                if (mcp::widgetStateNamedLooperOk(ev.widget) && std::find(loopers.begin(), loopers.end(), ev.widget) == loopers.end())
                    loopers.emplace_back(ev.widget);
            if (!loopers.empty()) {
                McpHost::PdLockScope const lock(*processor);
                for (auto const& w : loopers)
                    bindWidgetStateLocked(w.c_str());
            }
        }
        for (auto const& ev : events) {
            auto const at = static_cast<std::size_t>(std::find(widgets.begin(), widgets.end(), ev.widget) - widgets.begin());
            juce::Array<juce::var> args;
            args.add(juce::String(ev.kind == mcp::WidgetAskKind::Hello ? "hello" : "ask"));
            args.add(canvases[at]); // the tab the widget sits in (its wire key), else "main": the focused tab, the key every verb takes
            args.add(juce::String::fromUTF8(ev.widget));
            args.add(ev.rev);
            // An ask may name the box it came from (the 5th argument, `p` + hex, validated by the receiver): with two boxes of one widget it is all that tells the AI which one was asked.
            // A hello has none, and a server that reads four arguments ignores it.
            if (ev.kind == mcp::WidgetAskKind::Ask && ev.addr[0] != 0) args.add(juce::String::fromUTF8(ev.addr));
            sendReply("/pd/widget_ask", args);
        }
    }
    // The artist's answers to a proposal (capability widget_event): ONE event each on the existing address, `/pd/widget_ask <use|no|back|another>
    // <canvas> <widget> <rev> <paddr>` (the kind word is free there: no new schema event). The canvas is found the way an ask's is. The 5th
    // argument is the sending object's address (`p` + hex, validated by the queue: no free text), the token a widget's `end <rev> <paddr>` carries:
    // with two boxes of one widget (an ai.seq bass and a glitch) at one rev it is all that tells the AI which one was pressed. A server that
    // reads four arguments ignores it.
    {
        std::vector<mcp::WidgetEvent> answered;
        mcp::WidgetEvent answer;
        while (widgetAsk->events.pop(answer))
            answered.push_back(answer);
        if (!answered.empty()) {
            std::vector<std::string> widgets;
            for (auto const& ev : answered)
                if (std::find(widgets.begin(), widgets.end(), ev.widget) == widgets.end()) widgets.emplace_back(ev.widget);
            auto const canvases = processor ? mcpWidgetAskCanvases(*processor, widgets)
                                            : std::vector<juce::String>(widgets.size(), juce::String("main"));
            for (auto const& ev : answered) {
                auto const at = static_cast<std::size_t>(std::find(widgets.begin(), widgets.end(), ev.widget) - widgets.begin());
                juce::Array<juce::var> args;
                args.add(juce::String(mcp::widgetEventKindWord(ev.kind)));
                args.add(canvases[at]);
                args.add(juce::String::fromUTF8(ev.widget));
                args.add(ev.rev);
                args.add(juce::String::fromUTF8(ev.addr));
                sendReply("/pd/widget_ask", args);
            }
        }
        // The console says only what is wrong, and not often: a malformed event or a full queue, at most once per kWidgetEventLogGapMs with
        // the count since the last line. An event dropped by a rate limit (a double click's second one, a flood the global budget sheds)
        // prints nothing. takeCounts runs every tick (it resets the counters); the gate sums what waits.
        mcp::WidgetEventLogCounts said;
        if (widgetAsk->eventLog.take(widgetAsk->events.takeCounts(), mcpAskNowMs(), said) && processor) {
            juce::StringArray parts;
            if (said.malformed) parts.add(juce::String(said.malformed) + " without a widget name (ai.<word> or nature.<word>), a whole-number rev, an address (p<hex>) and use, no, back or another");
            if (said.full) parts.add(juce::String(said.full) + " while the event queue was full");
            auto const line = "ai-event: not sent to the AI (counted since the last such line, one line per "
                + juce::String(static_cast<int>(mcp::kWidgetEventLogGapMs / 1000)) + " s at most): " + parts.joinIntoString("; ");
            McpHost::PdLockScope const lock(*processor);
            post("%s", line.toRawUTF8());
        }
    }
    // Live widget history: a server that switched the watch on and is gone (no v2 session, nothing for 15 s) is not told: the watch goes
    // off, so the receivers cost one atomic read again and no event is made for nobody. A server that comes back says `on` again with
    // its next handshake. Checked only while the watch is on (the session list takes a lock).
    if (widgetAsk->states.watching() && serverQuiet())
        widgetAsk->states.setWatching(false);
    // Live widget history: a widget quiet for 1 s with a new rev is ONE event. The canvas is "main": the server reads the state by
    // the widget's name, not by tab, so no walk of the patches is made for it. Nothing is popped while no server can be told (the state
    // would count as forwarded). The console line for what was refused is said at most once a second.
    {
        auto const now = mcpAskNowMs();
        mcp::WidgetStateEvent st;
        while (canReply() && widgetAsk->states.popDue(st, now)) {
            juce::Array<juce::var> args;
            args.add(juce::String("state"));
            args.add(juce::String("main"));
            args.add(juce::String::fromUTF8(st.widget));
            args.add(st.rev);
            sendReply("/pd/widget_ask", args);
        }
        if (processor && now - widgetAsk->statePostedMs >= McpWidgetAskState::kStatePostGapMs) {
            auto const sc = widgetAsk->states.takeCounts();
            if (sc.malformed || sc.namedEvicted) {
                widgetAsk->statePostedMs = now;
                juce::StringArray parts;
                if (sc.malformed) parts.add(juce::String(sc.malformed) + " state frame(s) `end` without a whole-number rev");
                if (sc.namedEvicted) parts.add(juce::String(sc.namedEvicted) + " named looper(s) beyond the " + juce::String(mcp::kWidgetStateNamedMax) + " watched: the longest idle ones were dropped from the history");
                auto const line = "ai-state: not watched by the AI: " + parts.joinIntoString("; ");
                McpHost::PdLockScope const lock(*processor);
                post("%s", line.toRawUTF8());
            }
        }
    }
    auto const c = widgetAsk->queue.takeCounts();
    if (processor && (c.malformed || c.rateLimited || c.full)) {
        juce::StringArray parts;
        if (c.rateLimited) parts.add(juce::String(c.rateLimited) + " within 2 s of the same widget's last ask");
        if (c.malformed) parts.add(juce::String(c.malformed) + " without a widget name (ai.<word> or nature.<word>) and a whole-number rev (a focus also needs the widget object's address)");
        if (c.full) parts.add(juce::String(c.full) + " while the ask queue was full");
        // A Pd console line (post), not logMessage: the artist sees it and the AI's console history has it too.
        auto const line = "ai-ask: not sent to the AI: " + parts.joinIntoString("; ");
        McpHost::PdLockScope const lock(*processor);
        post("%s", line.toRawUTF8());
    }
}

// ═══════════════════════════════════════════════════════════════════════════

MCPBridge::MCPBridge(PluginProcessor* proc, int inPort, int outPort)
    : processor(proc)
    , listenPort(inPort)
    , sendPort(outPort)
    , probeManager(this)
{
    commandTable(); // a bad verb table must fail here, at startup, not on the first message
    sender.setRouter(&v2Router); // P4.1 S3
    v2Done->queue = &sender;
    controlWindow = std::make_unique<McpControlWindow>();
    widgetAsk = std::make_unique<McpWidgetAskState>(*this);
    voiceCaptureBuffer.resize(MAX_VOICE_CAPTURE_SAMPLES, 0.0f);
    bootToken = juce::String(juce::Time::getMillisecondCounter()) + "-"
        + juce::String::toHexString(juce::Random::getSystemRandom().nextInt());

    // Persist the identity sidecar on ANY save — GUI Ctrl+S, Save-As, or the
    // MCP save. Without this a manual save left the sidecar stale and every
    // object added since the last MCP save lost its tempId on reload.
    if (processor) {
        // P3.5 S5: a GUI retype recreates the box (text_setto appends it, so no index rule can follow it): the
        // id moves to the new box. The old pointer is only a key here; moveId does nothing if the box survived.
        processor->onObjectRetyped = [p = processor](t_gobj* from, t_gobj* to) {
            McpHost::PdLockScope lock(*p);
            p->getMcp()->identity.moveId(from, to);
        };
        processor->onCanvasSaved = [p = processor](t_glist* g, juce::String const& path) {
            // P3.5 S5 (L9): plugdata reloads every instance of a saved abstraction right after this hook; leave a
            // tombstone per bound instance so the ids rebind to the recreated boxes.
            auto fileName = juce::File(path).getFileName();
            if (fileName.endsWith(".m~.pd"))
                fileName = fileName.dropLastCharacters(3); // getAbstractionFileName's spelling
            p->getMcp()->tombstoneAbstractionInstances(fileName);
            // Review M5: build the sidecar now (the hook runs inside plugdata's save, under the Pd lock), hash the .pd
            // and write it after the save returned, off the lock.
            juce::var sidecar;
            {
                McpHost::PdLockScope lock(*p);
                sidecar = buildIdentitySidecar(p, reinterpret_cast<t_canvas*>(g));
            }
            juce::MessageManager::callAsync([p, sidecar, path] {
                auto const error = writeIdentitySidecarFile(sidecar, juce::File(path));
                if (error.isNotEmpty())
                    p->logMessage("MCP identity: " + error);
            });
        };
    }

    start();
}

MCPBridge::~MCPBridge()
{
    shutdown();
    {
        std::lock_guard<std::mutex> const l(v2Done->lock); // P4.1 S3: a work token released from now on reports nothing
        v2Done->queue = nullptr;
    }
    // Phase 4: release any still-armed control receiver (the Pd instance is
    // still alive at this point — members destruct before ~PdInstance).
    if (controlWindow && controlWindow->receiver) {
        sys_lock();
        controlWindow->unbindReceiver();
        sys_unlock();
    }
}

void MCPBridge::rebind(int const newListenPort, int const newSendPort)
{
    bool const wasActive = active.load() || v2Server.running();
    stop();
    listenPort = newListenPort;
    sendPort = newSendPort;
    if (wasActive)
        start();
}

void MCPBridge::shutdown()
{
    if (shuttingDown.exchange(true, std::memory_order_acq_rel))
        return;
    stop(); // receiver, command worker, timer
    // The render loop checks isShuttingDown() every block; voice analysis is short. A job that does not end
    // in 10 s is logged and waited for by the pool's own destructor.
    if (!jobPool.removeAllJobs(true, 10000))
        std::fprintf(stderr, "MCP bridge: a background job did not stop within 10 s at shutdown\n");
}

void MCPBridge::postMessage(std::function<void()> fn)
{
    // P4.1 S3: the posted work replies for the request that posted it (e.g. /pd/clear's /pd/cleared, rule 2b).
    juce::MessageManager::callAsync([weak = juce::WeakReference<MCPBridge>(this), fn = std::move(fn), work = mcp::v2::captureWork()] {
        mcp::v2::WorkScope const scope(work); // the request is done only when this hop is
        if (weak.get() != nullptr)
            fn();
    });
}

void MCPBridge::runJob(std::function<void()> job)
{
    if (isShuttingDown())
        return;
    jobPool.addJob([job = std::move(job), work = mcp::v2::captureWork()] {
        mcp::v2::WorkScope const scope(work);
        job();
    });
}

bool MCPBridge::start()
{
    if (active.load()) {
        startV2(); // the v2 slot may have been taken by another bridge of this process at the first start
        bindWidgetAsk();
        return true;
    }

    // Loopback only: other hosts on the LAN must not be able to drive the patch.
    listenSocket = std::make_unique<juce::DatagramSocket>(false);
    bool const recvOk = listenSocket->bindToPort(listenPort, "127.0.0.1")
        && receiver.connectToSocket(*listenSocket);
    if (!recvOk)
        listenSocket.reset();
    sender.setUdpEnabled(recvOk);
    startCommandWorker(); // before any listener: nothing may arrive with no worker (P4.1 S3: v2 needs it without UDP)
    if (recvOk) {
        receiver.addListener(this);
        active.store(true);
        reportedConnected = false;
        reportedLost = false;
        statusMessage = {};
        if (processor) {
            processor->logMessage("MCP bridge listening on UDP 127.0.0.1:" + juce::String(listenPort));
        }
    } else {
        statusMessage = "port " + juce::String(listenPort) + " in use";
        if (processor) {
            processor->logError("MCP bridge: could not bind UDP " + juce::String(listenPort) + " (port in use?)");
        }
    }

    sender.connect("127.0.0.1", sendPort);
    senderHost = "127.0.0.1";
    senderPort = sendPort;

    // P4.1 S2: v2 has its own TCP port and token, so it starts even when the UDP port is taken (L22).
    startV2();
    if (canReply())
        bindWidgetAsk(); // proof3 3c: a widget's ask has somewhere to go only while the bridge serves
    return active.load();
}

namespace {
std::int64_t v2NowMs() // the router's clock (ReplyQueue::nowMs is the same steady clock)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
}

bool MCPBridge::startV2()
{
    if (v2Server.running())
        return true;
    mcp::v2::ServerConfig config;
    config.preferredPort = listenPort; // TCP and UDP port numbers are separate
    config.discoveryPath = mcp::v2::defaultDiscoveryPath();
    config.bridgeVersion = "11.18";
    config.bootToken = bootToken.toStdString();
    config.caps = capabilityList();
    config.caps.push_back("protocol_v2");
    config.log = [proc = processor](std::string const& line) {
        if (proc)
            proc->logMessage(juce::String::fromUTF8(line.c_str())); // a lock-free console queue: any thread
    };
    // P4.1 S3: requests in, sessions in and out, the async deadline clock. All on V2 threads: they only post.
    config.onRequest = [this](int session, mcp::v2::Request request) { return admitV2(session, std::move(request)); };
    config.onStatus = [this](int session, mcp::v2::Request request) { return v2Router.status(session, request.id, request.key, v2NowMs()); };
    config.onSessionOpened = [this](int session, bool telemetry, std::string const& name) { v2Router.sessionOpened(session, telemetry, name); };
    config.onSessionClosed = [this](int session) { v2Router.sessionClosed(session); };
    config.onTick = [this] {
        if (v2Router.hasPending())
            sender.tick();
    };
    v2Router.reopen();
    std::string reason;
    if (v2Server.start(std::move(config), reason))
        return true;
    if (processor)
        processor->logMessage("MCP bridge: no v2 listener (" + juce::String::fromUTF8(reason.c_str()) + "); v1 UDP only");
    return false;
}

void MCPBridge::stopV2()
{
    v2Server.stop(); // sessions get bye{shutting_down}; their pending requests are dropped as they close
    v2Router.close(v2NowMs());
}


// V2Read thread: the same verb resolution as dispatchRegistered, the schema row, admission, then the identical
// juce::OSCMessage a datagram would give, posted to the one command worker.
std::optional<mcp::v2::RequestAnswer> MCPBridge::admitV2(int session, mcp::v2::Request request)
{
    auto const address = juce::String::fromUTF8(request.verb.c_str());
    auto path = address;
    while (path.startsWith("/"))
        path = path.substring(1);
    auto parts = juce::StringArray::fromTokens(path, "/", "");
    parts.removeEmptyStrings();
    mcp::v2schema::VerbMeta const* meta = nullptr;
    if (!parts.isEmpty()) {
        auto const& table = commandTable();
        auto const domain = parts[0].toStdString();
        auto const pathVerb = parts.size() > 1 ? parts[1].toStdString() : std::string();
        auto const source = table.sourceOf(domain);
        std::string arg0;
        if (source != mcp::VerbSource::Path && !request.args.empty()) {
            auto const& a = request.args.front();
            arg0 = a.type == 's' ? a.s : a.type == 'i' ? std::to_string(a.i) : std::string();
        }
        auto const verb = mcp::resolveVerb(source, pathVerb, arg0);
        if (table.find(domain, verb) != nullptr) {
            meta = mcp::v2schema::findVerb(domain, verb);
            if (!meta && table.hasDomain(domain))
                meta = mcp::v2schema::findVerb(domain, "");
        }
    }
    // The identical message a datagram would give. Built first: an address JUCE refuses is a bad frame, not a crash.
    std::optional<juce::OSCMessage> message;
    try {
        message.emplace(juce::OSCAddressPattern(address));
        for (auto const& a : request.args) {
            if (a.type == 'i')
                message->addArgument(static_cast<juce::int32>(a.i));
            else if (a.type == 'f')
                message->addArgument(a.f);
            else
                message->addArgument(juce::String::fromUTF8(a.s.c_str())); // NUL-free and valid UTF-8 (codec)
        }
    } catch (...) { // juce::OSCFormatError: its what() is generic
        return mcp::v2::RequestAnswer { mcp::v2::encodeSynth(request.id, mcp::v2schema::Outcome::Rejected, mcp::v2::ErrorCode::BadFrame,
            "not a valid OSC message: " + mcp::v2::json::truncateUtf8(request.verb, 128)), false };
    }

    if (meta && static_cast<int>(request.args.size()) < meta->minArgs) // L31: the handler would read past the end
        return mcp::v2::RequestAnswer { mcp::v2::encodeSynth(request.id, mcp::v2schema::Outcome::Rejected, mcp::v2::ErrorCode::BadFrame,
            request.verb + " needs at least " + std::to_string(meta->minArgs) + " argument(s)"), false };
    auto admission = v2Router.admit(session, request, meta, v2NowMs());
    if (admission.reply)
        return mcp::v2::RequestAnswer { std::move(*admission.reply), admission.closeSession };
    if (!admission.origin)
        return std::nullopt; // S4: joined a running request under its key: it must NOT run again (S4 review CRITICAL)
    auto work = std::make_shared<mcp::v2::Work>(admission.origin, [gate = v2Done](mcp::v2::OriginPtr const& o) { gate->done(o); });
    if (!commandWorker.post(Command { std::move(*message), work })) {
        work->disarm(); // answered here instead
        v2Router.drop(admission.origin);
        return mcp::v2::RequestAnswer { mcp::v2::encodeSynth(request.id, mcp::v2schema::Outcome::Rejected, mcp::v2::ErrorCode::ShuttingDown,
            "the bridge is not running commands"), false };
    }
    return std::nullopt;
}

bool MCPBridge::startV2ForTests()
{
    return startV2();
}

void MCPBridge::ageServerActivityForTests(juce::uint32 agoMs)
{
    lastServerActivity.store(static_cast<juce::int64>(static_cast<juce::uint32>(juce::Time::getMillisecondCounter() - agoMs)));
}

void MCPBridge::setReplySinkForTests(std::function<void(juce::OSCMessage const&)> sink)
{
    sender.setSink(std::move(sink));
    sender.setUdpEnabled(true); // the sink stands for the UDP target
    startCommandWorker();
    active.store(true);
    bindWidgetAsk();
}

void MCPBridge::stop()
{
    // P12a.1 review L3: no flow mode without a running bridge (the event goes out while the listeners still run).
    if (processor)
        if (auto* host = processor->getMcp())
            host->bridgeStopping();
    sender.drain(500); // that event out before the sockets and sessions close
    unbindWidgetAsk(); // proof3 3c: no ask receiver without a running bridge
    stopTimer();
    bool const v2WasRunning = v2Server.running();
    stopV2(); // P3.4 S8 order: listeners before the worker
    if (!active.load()) {
        commandWorker.stop(); // P4.1 S3: started for v2 even when the UDP bind failed
        setWidgetStateWatch(false); // a `/chat/widget_watch on` still in flight must not survive the stop (the watch is off at start)
        if (v2WasRunning && processor)
            processor->logMessage("MCP bridge stopped");
        return;
    }

    receiver.removeListener(this);
    receiver.disconnect();
    listenSocket.reset();
    commandWorker.stop(); // the running command finishes; queued ones are dropped
    setWidgetStateWatch(false); // after the last command: an `on` in flight must not survive the stop (the watch is off at start)
    {
        std::lock_guard<std::mutex> lock(toyLock); // the toy box: no server, no cards (the next handshake sends them again)
        toyCards.clear();
    }
    toyRev.fetch_add(1, std::memory_order_acq_rel);
    sender.disconnect();
    sender.setUdpEnabled(false);
    active.store(false);
    reportedConnected = false;
    reportedLost = false;
    statusMessage = {};
    if (processor) {
        processor->logMessage("MCP bridge stopped");
    }
}

bool MCPBridge::isConnected() const
{
    return active.load();
}

juce::String MCPBridge::getStatus() const
{
    // S6 (O3): the v2 sessions by name, the editor marked. Prefixed "connected", so panels match on the prefix.
    if (auto const sessions = v2Router.sessionsSummary(); !sessions.empty())
        return "connected: " + juce::String::fromUTF8(sessions.data(), static_cast<int>(sessions.size()));
    if (!active.load()) return statusMessage.isNotEmpty() ? ("error: " + statusMessage) : juce::String("disabled");

    auto const last = lastServerActivity.load();
    if (last == 0) return "waiting for server";

    auto const elapsed = juce::Time::getMillisecondCounter() - last;
    if (elapsed > kServerQuietMs) {
        // Server went quiet. Emit once (lazily — the Advanced panel polls
        // getStatus(), which is where an artist would look).
        if (!reportedLost && processor) {
            processor->logError("MCP server connection lost");
            reportedLost = true;
        }
        return "disconnected";
    }

    return "connected";
}

bool MCPBridge::serverQuiet() const
{
    if (!v2Router.sessionsSummary().empty()) return false; // a v2 session sends no UDP heartbeat: it is there while it is open
    auto const last = lastServerActivity.load();
    return last == 0 || static_cast<juce::uint32>(juce::Time::getMillisecondCounter() - static_cast<juce::uint32>(last)) > kServerQuietMs;
}

void MCPBridge::noteServerActivity()
{
    bool const first = (lastServerActivity.load() == 0);
    lastServerActivity.store(juce::Time::getMillisecondCounter());
    if (first && !reportedConnected && processor) {
        processor->logMessage("MCP server connected");
        reportedConnected = true;
    }
    reportedLost = false;
}

juce::String MCPBridge::normalizeCanvas(const juce::String& name)
{
    juce::String s = name.trim();
    if (s.isEmpty() || s == "main") return "pd-main";
    // PRD Phase 3.1: root-file tab symbols are the raw file name (the bound
    // gl_name, e.g. "phase3_roundtrip_test.pd") — pass through unmangled so
    // canvas resolution and identity map keys agree.
    if (s.endsWith(".pd")) return s;
    while (s.startsWith("pd-")) s = s.substring(3);
    if (s.isEmpty()) return "pd-main";
    return "pd-" + s;
}

juce::String MCPBridge::canonicalCanvasKey(t_canvas* cnv)
{
    if (!cnv) return {};

    // Named subcanvases (gl_owner != nullptr) keep "pd-<gl_name>"
    if (cnv->gl_owner != nullptr) {
        juce::String name = cnv->gl_name ? juce::String::fromUTF8(cnv->gl_name->s_name) : juce::String();
        if (name.startsWith("pd-")) return name;
        if (name.isNotEmpty()) return "pd-" + name;
        return juce::String::formatted("pd-%p", cnv);
    }

    // Root canvas: bound file name (its gl_name, e.g. "X.pd") when bound
    if (cnv->gl_name && cnv->gl_name->s_name && cnv->gl_name->s_name[0] != '\0') {
        juce::String name = juce::String::fromUTF8(cnv->gl_name->s_name);
        if (name != "main" && name != "pd-main")
            return name;
    }

    // Fallback pointer-derived stable key
    return juce::String::formatted("canvas-%p", cnv);
}


// Compute native diagnostic graph facts under sys_lock(). Shared by standalone
// /pd/diagnose and inline conditional X-ray in batch_atomic.
#include "MCPBridgePdAccessors.h" // V1: mcp_canvas_switchedon_chain, canvas_getsr, canvas_getsignallength
#include "MCPBridgeStopFacts.h" // truth slice 3: where it stops, as facts

namespace {
// V1 (diagnose): `,"switchedOn":..,"blockSize":..,"sampleRate":..,"deviceOutChannels":N,"switched_off":[...],
// "dac_channels_missing":[...]`. switched_off = subpatches on this canvas whose [switch~] is off (their DSP does not
// run). A [dac~] channel above Pd's output channel count is silent ("dac~ channel 3 does not exist on this 2-out
// device"); channels come from the box's own args (default 1 2). Read only; caller holds the Pd lock.
juce::String mcpDiagnoseDeviceFacts(t_canvas* cnv, std::vector<t_gobj*> const& objs, std::vector<juce::String> const& names,
    std::vector<juce::String> const& classNames)
{
    int const outs = sys_get_outchannels();
    juce::String json = ",\"switchedOn\":" + juce::String(mcp_canvas_switchedon_chain(cnv) ? "true" : "false")
        + ",\"blockSize\":" + juce::String(canvas_getsignallength(cnv))
        + ",\"sampleRate\":" + juce::String(static_cast<double>(canvas_getsr(cnv)))
        + ",\"deviceOutChannels\":" + juce::String(outs) + ",\"switched_off\":[";
    bool first = true;
    for (size_t i = 0; i < objs.size(); ++i) {
        if (pd_class(&objs[i]->g_pd) != canvas_class) continue;
        auto* sub = reinterpret_cast<t_canvas*>(objs[i]);
        if (mcp_canvas_switchedon_chain(sub)) continue; // off here or in a parent
        if (!first) json += ",";
        first = false;
        json += "{\"tempId\":\"" + jsonEscape(names[i]) + "\",\"name\":\""
            + jsonEscape(sub->gl_name ? juce::String::fromUTF8(sub->gl_name->s_name) : juce::String()) + "\",\"note\":\"subpatch "
            + jsonEscape(names[i]) + " is switched off by [switch~]: its DSP does not run\"}";
    }
    json += "],\"dac_channels_missing\":[";
    first = true;
    for (size_t i = 0; i < objs.size(); ++i) {
        if (classNames[i] != "dac~") continue;
        t_object* ob = pd::Interface::checkObject(objs[i]);
        if (!ob || !ob->te_binbuf) continue;
        int const n = binbuf_getnatom(ob->te_binbuf);
        t_atom const* av = binbuf_getvec(ob->te_binbuf);
        std::vector<int> channels;
        for (int k = 1; k < n; ++k)
            if (av[k].a_type == A_FLOAT) channels.push_back(static_cast<int>(av[k].a_w.w_float));
        if (n <= 1) channels = { 1, 2 };
        for (int ch : channels) {
            if (ch >= 1 && ch <= outs) continue;
            if (!first) json += ",";
            first = false;
            json += "{\"tempId\":\"" + jsonEscape(names[i]) + "\",\"channel\":" + juce::String(ch) + ",\"outputs\":" + juce::String(outs)
                + ",\"note\":\"dac~ channel " + juce::String(ch) + " does not exist on this " + juce::String(outs) + "-out device: silent\"}";
        }
    }
    json += "]";
    return json;
}
} // namespace

juce::String MCPBridge::computeDiagnoseFacts(PluginProcessor* processor, t_canvas* cnv, const juce::String& canvasName)
{
    if (!processor || !cnv) return {};

    // 1. Objects: index, stable tempId (fallback: class#idx)
    std::vector<t_gobj*> objs;
    std::vector<juce::String> names;
    std::vector<juce::String> classNames;
    std::unordered_map<t_gobj*, juce::String> ptrToId;
    auto const* canvasIds = processor->getMcp()->identity.findCanvas(cnv);
    if (canvasIds)
        for (auto& [tid, ptr] : *canvasIds)
            if (ptr) ptrToId[ptr] = juce::String(tid);

    int idx = 0;
    for (t_gobj* y = cnv->gl_list; y; y = y->g_next, ++idx) {
        if (!y) continue;
        objs.push_back(y);
        t_class* cl = pd_class(&y->g_pd);
        const char* cName = cl ? class_getname(cl) : nullptr;
        classNames.push_back(juce::String(cName ? cName : ""));
        names.push_back(ptrToId.count(y)
            ? ptrToId[y]
            : (juce::String(cName ? cName : "unknown") + "#" + juce::String(idx)));
    }

    // 2. One linetraverser walk: signal edges + ALL wired inlets +
    //    rate-mismatched wires (PRD §2.2 `mismatched`)
    std::vector<std::pair<int, int>> sigEdges;         // (srcIdx, destIdx), signal only
    std::set<std::pair<int, int>> anyInletWired;       // (destIdx, inletNo), any type
    std::set<std::pair<int, int>> anyOutletWired;      // (srcIdx, outletNo), any type
    struct MismatchedWire { int src, srcOut, dest, destIn; bool srcIsSig; };
    std::vector<MismatchedWire> mismatchedWires;
    t_linetraverser lt;
    t_outconnect* oc = nullptr;
    linetraverser_start(&lt, cnv);
    while ((oc = linetraverser_next_nosize(&lt))) {
        int si = -1, di = -1;
        for (int i = 0; i < (int)objs.size(); ++i) {
            if (objs[i] == &lt.tr_ob->ob_g) si = i;
            if (objs[i] == &lt.tr_ob2->ob_g) di = i;
        }
        if (si < 0 || di < 0) continue;
        anyInletWired.insert({ di, lt.tr_inno });
        anyOutletWired.insert({ si, lt.tr_outno });
        bool srcIsSig = (lt.tr_outlet->o_sym == gensym("signal"));
        bool destIsSig = obj_issignalinlet(lt.tr_ob2, lt.tr_inno);
        // Control float → signal PARAMETER inlet (inlet >= 1) is the documented
        // Pd pattern for setting DSP params (e.g. hsl → [lop~] inlet 1 cutoff):
        // Pd stores the scalar in the signal inlet. Only flag ctl→sig on
        // inlet 0 (usually a mistaken audio input) and all sig→ctl wires.
        bool controlToParamInlet = !srcIsSig && destIsSig && lt.tr_inno >= 1;
        if (srcIsSig != destIsSig && !controlToParamInlet)
            mismatchedWires.push_back({ si, lt.tr_outno, di, lt.tr_inno, srcIsSig });
        if (srcIsSig)
            sigEdges.push_back({ si, di });
    }

    // 3. DSP cycles: DFS over signal edges (white/gray/black)
    std::vector<std::vector<int>> adj(objs.size());
    for (auto& e : sigEdges) adj[e.first].push_back(e.second);
    std::vector<int> color(objs.size(), 0);
    std::vector<int> path;
    std::vector<std::vector<int>> cycles;
    std::function<void(int)> dfs = [&](int u) {
        color[u] = 1;
        path.push_back(u);
        for (int v : adj[u]) {
            if (color[v] == 1) {
                std::vector<int> cyc;
                for (int k = (int)path.size() - 1; k >= 0; --k) {
                    cyc.push_back(path[k]);
                    if (path[k] == v) break;
                }
                std::reverse(cyc.begin(), cyc.end());
                cycles.push_back(cyc);
            } else if (color[v] == 0) {
                dfs(v);
            }
        }
        path.pop_back();
        color[u] = 2;
    };
    for (int i = 0; i < (int)objs.size(); ++i)
        if (color[i] == 0) dfs(i);

    // 4. Main-signal-inlet check + zeroed-VCA check
    std::set<std::pair<int, int>> mainSigUnwired; // (idx, 0)
    std::set<std::pair<int, int>> zeroedVcas;     // (idx, 1)
    idx = 0;
    for (t_gobj* y = cnv->gl_list; y; y = y->g_next, ++idx) {
        if (!y) continue;
        t_object* ob = pd::Interface::checkObject(y);
        bool hasDspMethod = (ob != nullptr && zgetfn(&y->g_pd, gensym("dsp")) != nullptr);
        bool mainWired = anyInletWired.count({ idx, 0 }) > 0;
        if (hasDspMethod && ob && obj_issignalinlet(ob, 0) && !mainWired)
            mainSigUnwired.insert({ idx, 0 });

        if (!ob) continue;
        char* tb = nullptr; int tsz = 0;
        mcpGetObjectText(ob, &tb, &tsz);
        juce::String text = (tb && tsz > 0)
            ? juce::String::fromUTF8(tb, static_cast<size_t>(tsz)).trim()
            : juce::String();
        if (tb) freebytes(tb, static_cast<size_t>(tsz) * sizeof(char));

        juce::String firstTok = text.upToFirstOccurrenceOf(" ", false, false);
        if (firstTok == "*~") {
            // Zeroed-VCA detection: multiplier is silent if it has NO float arg
            // and no inlet-1 wire (bare [*~]), OR an explicit arg of exactly 0
            // ([*~ 0] — a numeric arg parses as zero and locks the gain to silence).
            bool hasNonZeroFloatArg = false;
            bool hasZeroFloatArg = false;
            juce::String argTok = text
                .fromFirstOccurrenceOf(" ", false, false)
                .upToFirstOccurrenceOf(" ", false, false)
                .trim();
            if (argTok.isNotEmpty()) {
                char* endPtr = nullptr;
                const char* raw = argTok.toRawUTF8();
                double argVal = std::strtod(raw, &endPtr);
                if (endPtr != raw) { // numeric atom (symbol args like '*~' don't count)
                    if (argVal == 0.0) hasZeroFloatArg = true;
                    else hasNonZeroFloatArg = true;
                }
            }
            bool inlet1Wired = anyInletWired.count({ idx, 1 }) > 0;
            if ((!hasNonZeroFloatArg && !inlet1Wired) || (hasZeroFloatArg && !inlet1Wired))
                zeroedVcas.insert({ idx, 1 });
        }
    }

    // 4b. Structural completeness: orphans (zero wires on both sides) + dead-ends
    //     (inlet wired, output discarded). Wireless classes connect via send/receive
    //     SYMBOLS (no wire), GUI objects connect via their send/receive PROPERTIES,
    //     and comment/text/inlet/outlet are never wireable — all excluded, so the
    //     check fires only on a genuinely-dead DSP/control object (a forgotten wire),
    //     never on a legitimate wireless or cosmetic one.
    auto isWirelessOrCosmetic = [](const juce::String& c) {
        static const char* skip[] = {
            // wireless (symbol-addressed, no wire needed)
            "s", "r", "send", "receive", "s~", "r~", "send~", "receive~", "throw~", "catch~",
            // cosmetic / structural (never wireable)
            "comment", "text", "cnv", "canvas", "pd", "graph",
            // subpatch boundary ports
            "inlet", "inlet~", "outlet", "outlet~",
            // GUI (connect via send/receive properties, not wires)
            "bng", "tgl", "hsl", "vsl", "hradio", "vradio", "numbox", "floatatom", "symbolatom", "vu"
        };
        for (auto* k : skip) if (c == k) return true;
        return false;
    };
    auto isSink = [](const juce::String& c) {
        return c == "dac~" || c == "print" || c == "outlet" || c == "outlet~";
    };
    std::set<int> orphans;
    std::set<int> deadEnds;
    for (int i = 0; i < (int)objs.size(); ++i) {
        if (isWirelessOrCosmetic(classNames[(size_t)i])) continue;
        // Container (inline [pd] subpatch OR file-backed abstraction): a 0-port
        // container can still be alive via an internal [loadbang]/[metro]/[r], and
        // we cannot see inside from here — so NEVER flag a container as an orphan.
        // canvas_class covers BOTH; class-name strings miss abstractions, whose
        // class name is the abstraction's own name (not "pd").
        if (pd_class(&objs[(size_t)i]->g_pd) == canvas_class) continue;
        t_object* ob = pd::Interface::checkObject(objs[(size_t)i]);
        if (!ob) continue;
        int nin = obj_ninlets(ob), nout = obj_noutlets(ob);
        if (nin + nout <= 0) continue;
        bool hasIn = false, hasOut = false;
        for (auto& p : anyInletWired) if (p.first == i) { hasIn = true; break; }
        for (auto& p : anyOutletWired) if (p.first == i) { hasOut = true; break; }
        if (!hasIn && !hasOut) orphans.insert(i);
        else if (hasIn && !hasOut && nout > 0 && !isSink(classNames[(size_t)i])) deadEnds.insert(i);
    }

    // 5. Build JSON — cycles, unscheduled, dangling, zeroed
    auto nameOf = [&](int i) { return jsonEscape((i >= 0 && i < (int)names.size()) ? names[(size_t)i] : juce::String("?")); };
    juce::String json = "{\"canvas\":\"" + jsonEscape(canvasName) + "\",\"objectCount\":" + juce::String(objs.size());
    json += ",\"dsp_cycles\":[";
    for (size_t c = 0; c < cycles.size(); ++c) {
        if (c > 0) json += ",";
        json += "[";
        for (size_t k = 0; k < cycles[c].size(); ++k) {
            if (k > 0) json += ",";
            json += "\"" + nameOf(cycles[c][k]) + "\"";
        }
        json += "]";
    }
    json += "],\"unscheduled\":[";
    {
        std::set<int> unscheduled;
        for (auto& cyc : cycles) for (int m : cyc) unscheduled.insert(m);
        bool first = true;
        for (int m : unscheduled) {
            if (!first) json += ",";
            json += "\"" + nameOf(m) + "\"";
            first = false;
        }
    }
    json += "],\"dangling_main_sig\":[";
    {
        bool first = true;
        for (auto& z : mainSigUnwired) {
            if (!first) json += ",";
            json += "\"" + nameOf(z.first) + "\"";
            first = false;
        }
    }
    json += "],\"zeroed_vcgs\":[";
    {
        bool first = true;
        for (auto& z : zeroedVcas) {
            if (!first) json += ",";
            json += "{\"tempId\":\"" + nameOf(z.first) + "\",\"inlet\":" + juce::String(z.second) + "}";
            first = false;
        }
    }
    json += "],\"mismatched\":[";
    {
        bool first = true;
        for (auto& w : mismatchedWires) {
            if (!first) json += ",";
            json += "{\"srcId\":\"" + nameOf(w.src) + "\",\"srcOut\":" + juce::String(w.srcOut)
                  + ",\"destId\":\"" + nameOf(w.dest) + "\",\"destIn\":" + juce::String(w.destIn)
                  + ",\"dir\":\"" + (w.srcIsSig ? "sig->ctl" : "ctl->sig") + "\"}";
            first = false;
        }
    }
    json += "],\"orphans\":[";
    {
        bool first = true;
        for (int o : orphans) {
            if (!first) json += ",";
            json += "\"" + nameOf(o) + "\"";
            first = false;
        }
    }
    json += "],\"dead_ends\":[";
    {
        bool first = true;
        for (int o : deadEnds) {
            if (!first) json += ",";
            json += "\"" + nameOf(o) + "\"";
            first = false;
        }
    }
    json += "]";
    json += mcpDiagnoseDeviceFacts(cnv, objs, names, classNames); // V1: switch~ state, dac~ channels the device lacks
    json += "}";
    return json;
}

MCPBridge::MasterMeterResult MCPBridge::computeMasterMeter(PluginProcessor* processor, t_canvas* cnv, const juce::String& canvasName)
{
    MasterMeterResult res;
    if (!processor || !cnv) return res;

    // Search for master sinks on this canvas in priority order:
    // 1. [dac~]
    // 2. [throw~]
    // 3. [catch~]
    // 4. [out~]
    std::vector<t_object*> dacObjs;
    std::vector<t_object*> throwObjs;
    std::vector<t_object*> catchObjs;
    std::vector<t_object*> outObjs;

    for (t_gobj* y = cnv->gl_list; y; y = y->g_next) {
        if (!y) continue;
        t_object* ob = pd::Interface::checkObject(y);
        if (!ob) continue;
        t_class* cl = pd_class(&y->g_pd);
        const char* cName = cl ? class_getname(cl) : nullptr;
        if (!cName) continue;
        juce::String cStr(cName);
        if (cStr == "dac~") dacObjs.push_back(ob);
        else if (cStr == "throw~") throwObjs.push_back(ob);
        else if (cStr == "catch~") catchObjs.push_back(ob);
        else if (cStr == "out~") outObjs.push_back(ob);
    }

    std::vector<t_object*> targetSinks;
    bool isOutgoingCatch = false;
    if (!dacObjs.empty()) {
        targetSinks = dacObjs;
        res.masterType = "dac~";
        res.masterFound = true;
    } else if (!throwObjs.empty()) {
        targetSinks = throwObjs;
        res.masterType = "throw~";
        res.masterFound = true;
    } else if (!catchObjs.empty()) {
        targetSinks = catchObjs;
        res.masterType = "catch~";
        res.masterFound = true;
        isOutgoingCatch = true;
    } else if (!outObjs.empty()) {
        targetSinks = outObjs;
        res.masterType = "out~";
        res.masterFound = true;
    } else {
        res.masterFound = false;
        res.masterType = "none";
        return res;
    }

    std::set<t_object*> sinkSet(targetSinks.begin(), targetSinks.end());

    // Traverse all wires and measure signal on connections to/from the target sinks
    float maxPeak = 0.0f;
    double totalSumSq = 0.0;
    int64_t totalSamples = 0;
    mcp::ac::AcStats ac; // V1 AC taps: each wire's last block with its mean removed (a one-block snapshot)

    t_linetraverser lt;
    t_outconnect* oc = nullptr;
    linetraverser_start(&lt, cnv);
    while ((oc = linetraverser_next_nosize(&lt))) {
        bool match = false;
        if (isOutgoingCatch) {
            if (sinkSet.count(lt.tr_ob) && lt.tr_outno == 0) {
                match = true;
            }
        } else {
            if (sinkSet.count(lt.tr_ob2)) {
                match = true;
            }
        }

        if (!match) continue;

        t_signal* sig = outconnect_get_signal(oc);
        if (sig && sig->s_vec && sig->s_n > 0) {
            for (int i = 0; i < sig->s_n; ++i) {
                float s = sig->s_vec[i];
                float abs_s = std::abs(s);
                totalSumSq += (double)(s * s);
                if (abs_s > maxPeak) maxPeak = abs_s;
            }
            totalSamples += sig->s_n;
            mcp::ac::accumulateBlockMean(ac, sig->s_vec, sig->s_n);
        }
    }
    res.ac = mcp::ac::levelsOf(ac);
    res.acTone = mcp::ac::snapshotTone(ac);

    float rms = (totalSamples > 0) ? (float)std::sqrt(totalSumSq / (double)totalSamples) : 0.0f;
    res.rmsDb = (rms > 1e-7f) ? (20.0f * std::log10(rms)) : -100.0f;
    res.peakDb = (maxPeak > 1e-7f) ? (20.0f * std::log10(maxPeak)) : -100.0f;

    return res;
}

namespace {
// The objects of a canvas as the trace names them: the stable tempId, else "<class>#<position in gl_list>". Caller
// holds the Pd lock. Shared by the trace and by the armed trace's tap plan, so both key an object the same way.
struct TraceObjects {
    std::vector<t_gobj*> objs;
    std::vector<juce::String> names;
    std::vector<juce::String> classNames;
    std::vector<bool> hasTempId;
};

TraceObjects collectTraceObjects(PluginProcessor* processor, t_canvas* cnv)
{
    TraceObjects out;
    std::unordered_map<t_gobj*, juce::String> ptrToId;
    auto const* canvasIds = processor->getMcp()->identity.findCanvas(cnv);
    if (canvasIds)
        for (auto& [tid, ptr] : *canvasIds)
            if (ptr) ptrToId[ptr] = juce::String(tid);

    int idx = 0;
    for (t_gobj* y = cnv->gl_list; y; y = y->g_next, ++idx) {
        if (!y) continue;
        out.objs.push_back(y);
        t_class* cl = pd_class(&y->g_pd);
        const char* cName = cl ? class_getname(cl) : nullptr;
        juce::String clStr = cName ? juce::String(cName) : juce::String("unknown");
        out.classNames.push_back(clStr);
        bool const known = ptrToId.count(y) > 0;
        out.hasTempId.push_back(known);
        out.names.push_back(known ? ptrToId[y] : (clStr + "#" + juce::String(idx)));
    }
    return out;
}
} // namespace

using mcp::trace::peakToDb;

juce::String MCPBridge::computeSignalTrace(PluginProcessor* processor, t_canvas* cnv, const juce::String& canvasName, const TraceWindowView* window)
{
    if (!processor || !cnv) return "{\"error\":\"canvas not available\"}";

    // 1. Map objects and tempIds
    auto traceObjects = collectTraceObjects(processor, cnv);
    auto& objs = traceObjects.objs;
    auto& names = traceObjects.names;
    auto& classNames = traceObjects.classNames;

    int numObjs = (int)objs.size();
    std::vector<float> maxInPeak(numObjs, 0.0f);
    std::vector<float> maxOutPeak(numObjs, 0.0f);
    std::vector<int> incomingSigWires(numObjs, 0);
    std::vector<int> outgoingSigWires(numObjs, 0);
    // T2b (armed window): signal wires whose source outlet was not tapped carry no reading. They still count as wires
    // (the path exists) but add no level, and an object whose outgoing wires are ALL unread is not judged silent.
    std::vector<int> unreadOutWires(numObjs, 0);
    std::vector<int> unreadInWires(numObjs, 0);
    std::vector<std::unordered_map<int, float>> inletPeaks(numObjs);
    std::vector<std::unordered_map<int, std::vector<int>>> inletSources(numObjs);
    // CONTROL wires (non-signal): inlet -> upstream object indices. Needed to
    // name WHY a silent envelope never triggered (e.g. [sel 1] on the gate path
    // never matches the note velocity — the classic silent VCA).
    std::unordered_map<std::string, float> blockPeaks; // plain trace: the last block's peak per signal outlet

    t_linetraverser lt;
    t_outconnect* oc = nullptr;
    linetraverser_start(&lt, cnv);
    while ((oc = linetraverser_next_nosize(&lt))) {
        int si = -1, di = -1;
        for (int i = 0; i < numObjs; ++i) {
            if (objs[i] == &lt.tr_ob->ob_g) si = i;
            if (objs[i] == &lt.tr_ob2->ob_g) di = i;
        }
        if (si < 0 || di < 0) continue;

        bool isSig = (lt.tr_outlet->o_sym == gensym("signal"));
        if (!isSig) continue;

        float wirePeak = 0.0f;
        bool wireRead = true;
        if (window) {
            // The peak this outlet reached over the armed window (not the last block), if it was tapped.
            auto const hit = window->peaks.find(std::string(names[si].toRawUTF8()) + ":" + std::to_string(lt.tr_outno));
            if (hit != window->peaks.end()) wirePeak = hit->second;
            else wireRead = false;
        } else {
            t_signal* sig = outconnect_get_signal(oc);
            if (sig && sig->s_vec && sig->s_n > 0) {
                for (int k = 0; k < sig->s_n; ++k) {
                    float val = std::abs(sig->s_vec[k]);
                    if (val > wirePeak) wirePeak = val;
                }
            }
        }

        if (!window && wireRead) {
            auto& best = blockPeaks[std::string(names[si].toRawUTF8()) + ":" + std::to_string(lt.tr_outno)];
            best = std::max(best, wirePeak);
        }
        outgoingSigWires[si]++;
        incomingSigWires[di]++;
        inletSources[di][lt.tr_inno].push_back(si);
        if (!wireRead) {
            unreadOutWires[si]++;
            unreadInWires[di]++;
            continue;
        }
        if (wirePeak > maxOutPeak[si]) maxOutPeak[si] = wirePeak;
        if (wirePeak > maxInPeak[di]) maxInPeak[di] = wirePeak;
        inletPeaks[di][lt.tr_inno] = std::max(inletPeaks[di][lt.tr_inno], wirePeak);
    }
    // An object is judged on its output only when something about that output was read.
    auto outRead = [&](int i) { return outgoingSigWires[i] == 0 || unreadOutWires[i] < outgoingSigWires[i]; };

    constexpr float ALIVE_THRESH = 1e-4f; // -80 dBFS
    std::vector<juce::String> liveSources;
    std::vector<juce::String> silentGenerators;
    std::vector<juce::String> silentEnvelopes;
    float loudestLivePeak = 0.0f; // peak of the loudest live source — real "input" level

    int dacIndex = -1;
    for (int i = 0; i < numObjs; ++i) {
        const juce::String& c = classNames[i];
        if (c == "dac~") dacIndex = i;
        if (!outRead(i)) continue; // T2b: an outlet nobody tapped says nothing about the object

        bool isGen = (c == "osc~" || c == "phasor~" || c == "noise~" || c == "sig~" ||
                      c == "tabread4~" || c == "tabread~" || c == "tabplay~" || c == "adc~");
        bool isEnv = (c == "vline~" || c == "line~" || c == "adsr~" || c == "envgen~");

        if (isGen) {
            if (maxOutPeak[i] >= ALIVE_THRESH) {
                liveSources.push_back(names[i]);
                // [sig~] is a DC/control generator — its "peak" is a constant
                // (e.g. [sig~ 700] -> 700), not an audio level. Counting it as
                // the loudest live source reported an impossible +56.9 dBFS
                // "input level" (20*log10(700)) that contradicted /meter/master
                // (-7.1 dBFS). It still counts as a live source for path detection.
                if (c != "sig~")
                    loudestLivePeak = std::max(loudestLivePeak, maxOutPeak[i]);
            } else if (outgoingSigWires[i] > 0) {
                silentGenerators.push_back(names[i]);
            }
        } else if (isEnv) {
            if (maxOutPeak[i] < ALIVE_THRESH && outgoingSigWires[i] > 0) {
                silentEnvelopes.push_back(names[i]);
            }
        } else if (incomingSigWires[i] == 0 && outgoingSigWires[i] > 0 && maxOutPeak[i] >= ALIVE_THRESH) {
            liveSources.push_back(names[i]);
            loudestLivePeak = std::max(loudestLivePeak, maxOutPeak[i]);
        }
    }

    // Truth slice 3: where it stops is the stop walk's fact (MCPBridgeStopWalk.h), from the window's per-tap verdicts
    // (slice 2's judge); the plain trace judges the last block's raw peaks on the same floor. chokePoint is the
    // nearest stop's tempId and reason its kind code; no prose, no advice.
    std::unordered_map<std::string, mcp::verdict::Verdict> verdicts;
    if (window) {
        verdicts = window->verdicts;
    } else {
        for (auto const& [key, peak] : blockPeaks) {
            mcp::verdict::Verdict v;
            v.hasLevel = true;
            v.levelDb = peakToDb(peak);
            v.kind = mcp::verdict::hot(v.levelDb) ? mcp::verdict::Kind::Audible : mcp::verdict::Kind::Silent;
            verdicts[key] = v;
        }
    }
    mcp::stops::CanvasObjects const canvasObjects { objs, names, classNames };
    auto const walk = mcp::stops::walkCanvas(cnv, canvasObjects, verdicts);
    auto const& stop = walk.result.stop;
    // Review H3: a server that predates the stop facts reads "none" + this reason as "it sounds"; keep both exactly when
    // the walk says the output sounds, so a fork/server mismatch never lies. The output's id is in stopFacts only.
    // Option D: keyed on every output sounding (then no stop is chosen; the rows carry diesHere).
    bool const sounds = walk.result.hasStop && walk.result.allOutputsSound;
    juce::String const chokeReason = sounds ? juce::String("signal reaches master sink")
        : walk.result.hasStop ? juce::String(mcp::stops::kindName(stop.kind)) : juce::String("no_output");
    bool const stopped = !sounds && walk.result.hasStop && stop.node >= 0 && stop.kind != mcp::stops::StopKind::None;
    int const chokeIndex = stopped ? stop.node : -1;

    juce::String chokeName = (!sounds && walk.result.hasStop && stop.node >= 0 && stop.node < numObjs) ? names[stop.node] : juce::String("none");
    juce::String chokeClass = (chokeIndex >= 0 && chokeIndex < numObjs) ? classNames[chokeIndex] : "none";
    // Report real levels. When there is no choke point, fall back to the
    // loudest live source (input) and the peak arriving at dac~ (output) so
    // the trace agrees with /meter/master instead of a hardcoded -100 dBFS.
    float inDb = -100.0f;
    float outDb = -100.0f;
    if (chokeIndex >= 0 && chokeIndex < numObjs) {
        inDb = maxInPeak[chokeIndex] > 1e-7f ? (20.0f * std::log10(maxInPeak[chokeIndex])) : -100.0f;
        outDb = maxOutPeak[chokeIndex] > 1e-7f ? (20.0f * std::log10(maxOutPeak[chokeIndex])) : -100.0f;
    } else if (dacIndex >= 0 && dacIndex < numObjs) {
        inDb = loudestLivePeak > 1e-7f ? (20.0f * std::log10(loudestLivePeak)) : -100.0f;
        outDb = maxInPeak[dacIndex] > 1e-7f ? (20.0f * std::log10(maxInPeak[dacIndex])) : -100.0f;
    }

    juce::String json = "{";
    json += "\"canvas\":\"" + jsonEscape(canvasName) + "\",";
    json += "\"chokePoint\":\"" + jsonEscape(chokeName) + "\",";
    json += "\"class\":\"" + jsonEscape(chokeClass) + "\",";
    json += "\"inputLevelDb\":" + juce::String(inDb, 1) + ",";
    json += "\"outputLevelDb\":" + juce::String(outDb, 1) + ",";
    json += "\"reason\":\"" + jsonEscape(chokeReason) + "\",";
    json += "\"liveSources\":[";
    for (size_t i = 0; i < liveSources.size(); ++i) {
        if (i > 0) json += ",";
        json += "\"" + jsonEscape(liveSources[i]) + "\"";
    }
    json += "],\"silentEnvelopes\":[";
    for (size_t i = 0; i < silentEnvelopes.size(); ++i) {
        if (i > 0) json += ",";
        json += "\"" + jsonEscape(silentEnvelopes[i]) + "\"";
    }
    json += "]";

    // ── STAGES: the measured staircase along the path feeding dac~ ──────────
    // Every value is ALREADY measured above (maxOutPeak/maxInPeak); this only
    // orders the nodes along the signal path (source → dac~) so silence has a
    // LOCATION, not just a choke: "osc -12 → filt -14 → vca -100 ⛔ → dac -100".
    // Bounded to 40 rows; loops terminate via the visited set.
    std::vector<int> stageOrder;
    if (dacIndex >= 0 && dacIndex < numObjs) {
        std::vector<bool> seen(numObjs, false);
        std::vector<int> stack{dacIndex};
        seen[dacIndex] = true;
        while (!stack.empty() && (int)stageOrder.size() < 40) {
            int i = stack.back(); stack.pop_back();
            stageOrder.push_back(i);
            for (auto& kv : inletSources[i])
                for (int s : kv.second)
                    if (s >= 0 && s < numObjs && !seen[s]) { seen[s] = true; stack.push_back(s); }
        }
        // DFS post-order reversed = source → dac order (a DAG topo order).
        std::reverse(stageOrder.begin(), stageOrder.end());
    }
    json += ",\"stages\":[";
    for (size_t k = 0; k < stageOrder.size(); ++k) {
        int i = stageOrder[k];
        if (k > 0) json += ",";
        float inDbS = peakToDb(maxInPeak[i]);
        bool sink = (classNames[i] == "dac~" || classNames[i] == "out~");
        float outDbS = sink ? inDbS : peakToDb(maxOutPeak[i]);
        // T2b: a level nobody tapped is null, never -100 (that would read as a measured silence).
        bool const inUnread = incomingSigWires[i] > 0 && unreadInWires[i] == incomingSigWires[i];
        bool const outUnread = !sink && !outRead(i);
        json += "{\"tempId\":\"" + jsonEscape(names[i]) + "\",\"class\":\"" + jsonEscape(classNames[i]) + "\",";
        json += "\"inDb\":" + (inUnread ? juce::String("null") : juce::String(inDbS, 1))
              + ",\"outDb\":" + (outUnread ? juce::String("null") : juce::String(outDbS, 1));
        if (window)
            json += juce::String(",\"measured\":") + ((inUnread || outUnread) ? "false" : "true");
        json += "}";
    }
    json += "],\"stagesTruncated\":" + juce::String((int)stageOrder.size() >= 40 ? "true" : "false");
    if (window) {
        json += ",\"stopFacts\":" + mcp::stops::stopFactsJson(processor, cnv, canvasObjects, walk);
        json += window->extraJson;
    }
    json += "}";

    return json;
}

MCPBridge::TraceTapPlan MCPBridge::planTraceTaps(PluginProcessor* processor, t_canvas* cnv, const std::vector<std::string>& focus, int cap)
{
    TraceTapPlan plan;
    if (!processor || !cnv) return plan;

    auto const objects = collectTraceObjects(processor, cnv);
    int const numObjs = static_cast<int>(objects.objs.size());
    std::unordered_map<t_gobj*, int> indexOf;
    for (int i = 0; i < numObjs; ++i)
        indexOf[objects.objs[static_cast<size_t>(i)]] = i;

    // One tap per signal outlet that has a connection (the first connection stands for the outlet: they share a signal).
    std::vector<mcp::trace::SignalOutlet> outlets;
    std::vector<mcp::trace::SignalEdge> edges;
    std::vector<t_outconnect*> firstConnection;
    std::unordered_map<long long, int> outletSlot;
    t_linetraverser lt;
    linetraverser_start(&lt, cnv);
    while (t_outconnect* oc = linetraverser_next_nosize(&lt)) {
        if (lt.tr_outlet->o_sym != gensym("signal")) continue;
        auto const si = indexOf.find(&lt.tr_ob->ob_g);
        auto const di = indexOf.find(&lt.tr_ob2->ob_g);
        if (si == indexOf.end() || di == indexOf.end()) continue;
        edges.push_back({ si->second, di->second });
        long long const key = static_cast<long long>(si->second) * 1024 + lt.tr_outno;
        if (outletSlot.emplace(key, static_cast<int>(outlets.size())).second) {
            outlets.push_back({ si->second, lt.tr_outno, std::string(objects.names[static_cast<size_t>(si->second)].toRawUTF8()) });
            firstConnection.push_back(oc);
        }
    }
    plan.signalOutlets = static_cast<int>(outlets.size());

    auto const ordered = mcp::trace::orderAlongSignal(outlets, edges, numObjs);
    auto const choice = mcp::trace::chooseTaps(outlets, ordered, focus, cap);
    plan.sampled = choice.sampled;
    std::vector<char> picked(outlets.size(), 0);
    for (int idx : choice.picked) {
        picked[static_cast<size_t>(idx)] = 1;
        auto const& o = outlets[static_cast<size_t>(idx)];
        TraceTapPlan::Tap tap;
        tap.name = o.name;
        tap.target = objects.hasTempId[static_cast<size_t>(o.obj)] ? objects.names[static_cast<size_t>(o.obj)] : juce::String(o.obj);
        tap.outlet = o.outlet;
        tap.cls = objects.classNames[static_cast<size_t>(o.obj)];
        tap.oc = firstConnection[static_cast<size_t>(idx)];
        plan.taps.push_back(std::move(tap));
    }
    for (int idx : ordered)
        if (!picked[static_cast<size_t>(idx)])
            plan.untapped.push_back(outlets[static_cast<size_t>(idx)].name + ":" + std::to_string(outlets[static_cast<size_t>(idx)].outlet));
    return plan;
}

juce::String MCPBridge::computeClusters(PluginProcessor* processor, t_canvas* cnv, const juce::String& canvasName)
{
    if (!processor || !cnv) return "{\"clusters\":[]}";

    std::vector<t_gobj*> objs;
    std::vector<juce::String> names;
    std::vector<juce::String> classNames;
    std::unordered_map<t_gobj*, int> ptrToIdx;

    std::unordered_map<t_gobj*, juce::String> ptrToId;
    auto const* canvasIds = processor->getMcp()->identity.findCanvas(cnv);
    if (canvasIds)
        for (auto& [tid, ptr] : *canvasIds)
            if (ptr) ptrToId[ptr] = juce::String(tid);

    int idx = 0;
    for (t_gobj* y = cnv->gl_list; y; y = y->g_next, ++idx) {
        ptrToIdx[y] = static_cast<int>(objs.size());
        objs.push_back(y);
        t_class* cl = pd_class(&y->g_pd);
        const char* cName = cl ? class_getname(cl) : nullptr;
        juce::String clStr = cName ? juce::String::fromUTF8(cName) : juce::String("unknown");
        classNames.push_back(clStr);
        names.push_back(ptrToId.count(y) ? ptrToId[y] : (clStr + "#" + juce::String(idx)));
    }

    int n = static_cast<int>(objs.size());
    if (n == 0) return "{\"clusters\":[]}";

    std::vector<int> parent(n);
    for (int i = 0; i < n; ++i) parent[i] = i;
    auto findRoot = [&](int a) {
        while (parent[a] != a) { parent[a] = parent[parent[a]]; a = parent[a]; }
        return a;
    };
    auto unite = [&](int a, int b) { int ra = findRoot(a), rb = findRoot(b); if (ra != rb) parent[ra] = rb; };

    t_linetraverser lt;
    t_outconnect* oc = nullptr;
    linetraverser_start(&lt, cnv);
    while ((oc = linetraverser_next_nosize(&lt))) {
        auto si = ptrToIdx.find(&lt.tr_ob->ob_g);
        auto di = ptrToIdx.find(&lt.tr_ob2->ob_g);
        if (si != ptrToIdx.end() && di != ptrToIdx.end()) unite(si->second, di->second);
    }

    std::unordered_map<int, std::vector<int>> groups;
    for (int i = 0; i < n; ++i) groups[findRoot(i)].push_back(i);

    juce::String json = "{\"clusters\":[";
    bool firstC = true;
    int cid = 0;
    for (auto& kv : groups) {
        auto& members = kv.second;
        bool hasSignal = false, hasBus = false;
        for (int m : members) {
            const juce::String& c = classNames[m];
            if (c.endsWithChar('~')) hasSignal = true;
            if (c == "catch~" || c == "dac~" || c == "out~") hasBus = true;
        }
        juce::String kind = hasBus ? "bus" : (hasSignal ? "signal" : "control");
        if (!firstC) json += ",";
        firstC = false;
        json += "{\"id\":\"c" + juce::String(++cid) + "\",\"kind\":\"" + jsonEscape(kind) + "\",\"objects\":[";
        for (size_t mi = 0; mi < members.size(); ++mi) {
            if (mi > 0) json += ",";
            json += "\"" + jsonEscape(names[members[mi]]) + "\"";
        }
        json += "]}";
    }
    json += "]}";
    return json;
}

// ── /pd/perf — CPU / DSP cost introspection (PRD 1.2) ───────────────────
// Live total host load (statusbar CPU meter) + a per-subpatch cost ESTIMATE
// from a weighted census of DSP objects. Weights are heuristic (kernel
// classes cost more than a bare *~), NOT measured block-time. Read-only.
namespace {

double mcpDspWeight(const juce::String& c)
{
    if (c == "fft~" || c == "ifft~" || c == "rfft~" || c == "rifft~" ||
        c == "conv~" || c == "convolve~" || c == "partconv~") return 8.0;
    if (c == "rev2~" || c == "rev3~" || c == "freeverb~" || c == "reverb~" ||
        c == "comb~" || c == "rev~") return 6.0;
    if (c == "delwrite~" || c == "delread~" || c == "delread4~" || c == "vd~" ||
        c == "tabread4~" || c == "tabread~" || c == "tabplay~" || c == "writesf~") return 3.0;
    if (c == "block~" || c == "switch~") return 2.0;
    return 1.0;
}

struct PerfNode {
    juce::String name;
    double weight = 0.0;
    int signalObjects = 0;
    std::map<juce::String, int> heavies;
};

// Sum ALL descendants of a canvas into weight/count/heavies with NO per-canvas
// output. Used to treat an abstraction instance as a single cost unit in the
// canvas that hosts it (so we don't leak rev3~.pd internals and the hosting
// subpatch shows a real weight).
double mcpSubtreeWeight(t_canvas* cnv, std::unordered_set<t_canvas*>& visited,
                        int depth, int& sig, std::map<juce::String, int>& heavies)
{
    if (!cnv || depth > 32 || visited.count(cnv)) return 0.0;
    visited.insert(cnv);

    double total = 0.0;
    for (t_gobj* y = cnv->gl_list; y; y = y->g_next) {
        t_class* cl = pd_class(&y->g_pd);
        if (cl == canvas_class) {
            total += mcpSubtreeWeight(reinterpret_cast<t_canvas*>(y), visited, depth + 1, sig, heavies);
            continue;
        }
        if (cl == clone_class) {
            int n = clone_get_n(y);
            for (int i = 0; i < n; ++i) {
                auto* inst = mcpCloneInstance(y, i);
                if (inst) total += mcpSubtreeWeight(reinterpret_cast<t_canvas*>(inst), visited, depth + 1, sig, heavies);
            }
            continue;
        }
        if (!zgetfn(&y->g_pd, gensym("dsp"))) continue;
        juce::String c = (cl && class_getname(cl))
            ? juce::String::fromUTF8(class_getname(cl)) : juce::String("~");
        double w = mcpDspWeight(c);
        total += w;
        sig += 1;
        if (w >= 3.0) heavies[c] += 1;
    }
    return total;
}

void mcpWalkPerf(t_canvas* cnv, const juce::String& path,
                 std::vector<PerfNode>& out,
                 std::unordered_set<t_canvas*>& visited, int depth)
{
    if (!cnv || depth > 24 || visited.count(cnv)) return;
    visited.insert(cnv);

    PerfNode node;
    node.name = path;

    for (t_gobj* y = cnv->gl_list; y; y = y->g_next) {
        t_class* cl = pd_class(&y->g_pd);
        if (cl == canvas_class) {
            auto* sub = reinterpret_cast<t_canvas*>(y);
            juce::String cname = (sub->gl_name && sub->gl_name->s_name)
                ? juce::String::fromUTF8(sub->gl_name->s_name) : juce::String("pd");
            if (canvas_isabstraction(sub)) {
                // Abstraction: fold its whole subtree into THIS canvas as one unit.
                std::unordered_set<t_canvas*> localVisited;
                int csig = 0; std::map<juce::String, int> ch;
                double w = mcpSubtreeWeight(sub, localVisited, depth + 1, csig, ch);
                node.weight += w;
                node.signalObjects += csig;
                for (auto& kv : ch) node.heavies[kv.first] += kv.second;
                node.heavies["[" + cname + "]"] += 1; // surface the abstraction itself
            } else {
                // Inline [pd name]: a real subpatch — emit it separately.
                mcpWalkPerf(sub, path + "/" + cname, out, visited, depth + 1);
            }
            continue;
        }
        if (cl == clone_class) {
            int n = clone_get_n(y);
            for (int i = 0; i < n; ++i) {
                auto* inst = mcpCloneInstance(y, i);
                if (!inst) continue;
                std::unordered_set<t_canvas*> localVisited;
                int csig = 0; std::map<juce::String, int> ch;
                double w = mcpSubtreeWeight(reinterpret_cast<t_canvas*>(inst), localVisited, depth + 1, csig, ch);
                node.weight += w;
                node.signalObjects += csig;
                for (auto& kv : ch) node.heavies[kv.first] += kv.second;
            }
            node.heavies["[clone]"] += 1;
            continue;
        }
        if (!zgetfn(&y->g_pd, gensym("dsp"))) continue;
        juce::String c = (cl && class_getname(cl))
            ? juce::String::fromUTF8(class_getname(cl)) : juce::String("~");
        double w = mcpDspWeight(c);
        node.weight += w;
        node.signalObjects += 1;
        if (w >= 3.0) node.heavies[c] += 1;
    }
    out.push_back(node);
}

} // anonymous namespace

juce::String MCPBridge::computePerfFacts(PluginProcessor* processor, t_canvas* cnv, const juce::String& canvasName)
{
    std::vector<PerfNode> nodes;
    {
        std::unordered_set<t_canvas*> visited;
        mcpWalkPerf(cnv, canvasName, nodes, visited, 0);
    }

    double totalWeight = 0.0;
    int totalSignal = 0;
    for (auto& n : nodes) { totalWeight += n.weight; totalSignal += n.signalObjects; }

    auto sorted = nodes;
    std::sort(sorted.begin(), sorted.end(), [](const PerfNode& a, const PerfNode& b) {
        return a.weight > b.weight;
    });

    juce::Array<juce::var> topArr;
    int limit = juce::jmin(static_cast<int>(sorted.size()), 8);
    for (int i = 0; i < limit; ++i) {
        auto& n = sorted[static_cast<size_t>(i)];
        auto* o = new juce::DynamicObject();
        o->setProperty("canvas", n.name);
        o->setProperty("weight", n.weight);
        o->setProperty("signalObjects", n.signalObjects);
        auto* h = new juce::DynamicObject();
        for (auto& kv : n.heavies) h->setProperty(kv.first, kv.second);
        o->setProperty("heavies", juce::var(h));
        topArr.add(juce::var(o));
    }

    float cpu = processor ? processor->getMcp()->gui().cpuUsage() : 0.0f;

    auto* root = new juce::DynamicObject();
    root->setProperty("dsp", pd_getdspstate() != 0);
    root->setProperty("cpu", static_cast<double>(cpu));
    root->setProperty("xruns", processor ? processor->getMcp()->xrunCount() : -1);
    if (mcp::audit::enabled()) { // P3.4 S7: Pd's symbol table size (symbols are never freed); audit runs only
        long symbols = 0;
        if (pd_this && pd_this->pd_symhash)
            for (int i = 0; i < SYMTABHASHSIZE; ++i)
                for (t_symbol* sym = pd_this->pd_symhash[i]; sym; sym = sym->s_next)
                    ++symbols;
        root->setProperty("symbols", static_cast<juce::int64>(symbols));
    }
    if (mcp::rt::guardLinked()) { // P3.4 S6: realtime-guard builds only
        root->setProperty("rtAllocs", static_cast<juce::int64>(mcp::rt::allocs()));
        root->setProperty("rtLocks", static_cast<juce::int64>(mcp::rt::locks()));
    }
    root->setProperty("canvases", static_cast<int>(nodes.size()));
    root->setProperty("signalObjects", totalSignal);
    root->setProperty("estimatedWeight", totalWeight);
    // Compiled Mode (hvcc) — expose it so MCP tools can warn: heavy ELSE /
    // MERDA abstractions + a DSP recompile can crash in Compiled Mode.
    {
        bool const compiled = SettingsFile::getInstance()->getProperty<bool>("hvcc_mode");
        root->setProperty("compiledMode", compiled);
    }
    root->setProperty("top", topArr);
    root->setProperty("note", "cpu is live host load; weight is an object-census estimate (kernels weighted heavier)");

    return juce::JSON::toString(juce::var(root));
}

// ── sanitizeLayout — inline minimal-deoverlap post-guard ────────────────
// Same algorithm as /pd/deoverlap (PAD 5, 10px snap, minimal-axis push) but
// using Pd-only bounds so it is safe to call inline under sys_lock from the
// batch_atomic path. Returns the number of objects moved.
int MCPBridge::sanitizeLayout(PluginProcessor* processor, t_canvas* cnv, int pad, int snap)
{
    if (!processor || !cnv) return 0;
    if (pad < 0) pad = 0;
    if (snap < 1) snap = 1;

    std::vector<t_gobj*> objs;
    for (t_gobj* y = cnv->gl_list; y; y = y->g_next) {
        if (mcpIsDecorativeBackground(y)) continue;
        objs.push_back(y);
    }
    if (objs.size() < 2) return 0;

    struct DR { t_gobj* g; int x, y, w, h; };
    std::vector<DR> rects;
    rects.reserve(objs.size());
    for (auto* g : objs) {
        int x = 0, y = 0, w = 0, h = 0;
        pd::Interface::getObjectBounds(cnv, g, &x, &y, &w, &h);
        rects.push_back({ g, x, y, w, h });
    }

    const int PAD = pad;
    const int MAXPASS = 24;
    auto snapTo = [snap](int v) { return (v / snap) * snap; };
    for (int pass = 0; pass < MAXPASS; pass++) {
        bool anyHit = false;
        for (size_t i = 0; i < rects.size(); i++) {
            for (size_t j = i + 1; j < rects.size(); j++) {
                auto& a = rects[i];
                auto& b = rects[j];
                bool hit = a.x < b.x + b.w + PAD && a.x + a.w + PAD > b.x
                        && a.y < b.y + b.h + PAD && a.y + a.h + PAD > b.y;
                if (!hit) continue;
                anyHit = true;
                int overlapX = std::min(a.x + a.w + PAD - b.x, b.x + b.w + PAD - a.x);
                int overlapY = std::min(a.y + a.h + PAD - b.y, b.y + b.h + PAD - a.y);
                if (overlapX <= overlapY) {
                    int acx = a.x + a.w / 2, bcx = b.x + b.w / 2;
                    int dx = std::max(snap, snapTo(overlapX + snap - 1));
                    b.x += (bcx >= acx ? dx : -dx);
                } else {
                    int acy = a.y + a.h / 2, bcy = b.y + b.h / 2;
                    int dy = std::max(snap, snapTo(overlapY + snap - 1));
                    b.y += (bcy >= acy ? dy : -dy);
                }
            }
        }
        // De-overlap objects that overlap region title bars
        for (auto const& rg : processor->getMcp()->session.getMcpRegions(cnv)) {
            if (rg.title.isEmpty()) continue;
            int rx = static_cast<int>(rg.x), ry = static_cast<int>(rg.y);
            int rw = static_cast<int>(rg.w), rh = 26;
            for (auto& r : rects) {
                if (r.x < rx + rw + PAD && r.x + r.w + PAD > rx
                 && r.y < ry + rh + PAD && r.y + r.h + PAD > ry) {
                    anyHit = true;
                    int targetY = ry + rh + PAD;
                    int snappedY = snapTo(targetY + snap - 1);
                    if (snappedY <= targetY) snappedY += snap;
                    r.y = snappedY;
                }
            }
        }
        if (!anyHit) break;
    }

    int moved = 0;
    for (auto& r : rects) {
        int ox = 0, oy = 0, ow = 0, oh = 0;
        pd::Interface::getObjectBounds(cnv, r.g, &ox, &oy, &ow, &oh);
        if (r.x != ox || r.y != oy) {
            pd::Interface::moveObject(cnv, r.g, r.x, r.y);
            moved++;
        }
    }
    if (moved > 0) canvas_dirty(cnv, 1);
    return moved;
}

// ── fixOcclusions — nudge boxes off wire paths ──────────────────────────
// Anchor-line vs box test (Liang-Barsky, same model as /pd/wire_occlusions).
// For each wire that passes through a box, shift that box horizontally (the
// minimal snapped amount) off the wire's x at the box's vertical centre.
// Bounded passes; geometry-only, no DSP touch.
int MCPBridge::fixOcclusions(PluginProcessor* processor, t_canvas* cnv, int pad, int snap)
{
    if (!processor || !cnv) return 0;
    if (snap < 1) snap = 1;

    auto lineHitsBox = [](double x1, double y1, double x2, double y2,
                          double bx, double by, double bw, double bh) {
        double minX = std::min(x1, x2), maxX = std::max(x1, x2);
        double minY = std::min(y1, y2), maxY = std::max(y1, y2);
        if (maxX < bx || minX > bx + bw || maxY < by || minY > by + bh) return false;
        double dx = x2 - x1, dy = y2 - y1, t0 = 0.0, t1 = 1.0;
        double p[4] = { -dx, dx, -dy, dy };
        double q[4] = { x1 - bx, bx + bw - x1, y1 - by, by + bh - y1 };
        for (int i = 0; i < 4; ++i) {
            if (p[i] == 0) { if (q[i] < 0) return false; }
            else {
                double t = q[i] / p[i];
                if (p[i] < 0) { if (t > t1) return false; if (t > t0) t0 = t; }
                else { if (t < t0) return false; if (t < t1) t1 = t; }
            }
        }
        return t0 < t1 && t0 > 0.05 && t1 < 0.95;
    };

    int totalMoved = 0;
    for (int pass = 0; pass < 3; pass++) {
        std::vector<t_gobj*> objs;
        for (t_gobj* y = cnv->gl_list; y; y = y->g_next) { if (mcpIsDecorativeBackground(y)) continue; objs.push_back(y); }
        if (objs.size() < 3) break;

        struct R { int x, y, w, h; };
        std::vector<R> rects(objs.size());
        std::unordered_map<t_gobj*, int> ptrToIdx;
        for (size_t i = 0; i < objs.size(); ++i) {
            int x = 0, yy = 0, w = 0, h = 0;
            pd::Interface::getObjectBounds(cnv, objs[i], &x, &yy, &w, &h);
            rects[i] = { x, yy, w, h };
            ptrToIdx[objs[i]] = static_cast<int>(i);
        }

        struct Edge { int si, di, outno, nout, inno, nin; };
        std::vector<Edge> edges;
        t_linetraverser lt;
        t_outconnect* oc = nullptr;
        linetraverser_start(&lt, cnv);
        while ((oc = linetraverser_next_nosize(&lt))) {
            auto si = ptrToIdx.find(&lt.tr_ob->ob_g);
            auto di = ptrToIdx.find(&lt.tr_ob2->ob_g);
            if (si == ptrToIdx.end() || di == ptrToIdx.end()) continue;
            edges.push_back({ si->second, di->second, lt.tr_outno, lt.tr_nout, lt.tr_inno, lt.tr_nin });
        }

        auto snapUp = [snap](int v) { return ((v + snap - 1) / snap) * snap; };
        bool anyMove = false;
        for (auto& e : edges) {
            int si = e.si, di = e.di;
            double x1 = mcpIoletX(rects[si].x, rects[si].w, e.outno, e.nout);
            double y1 = rects[si].y + rects[si].h;
            double x2 = mcpIoletX(rects[di].x, rects[di].w, e.inno, e.nin);
            double y2 = rects[di].y;
            for (size_t k = 0; k < objs.size(); ++k) {
                if ((int)k == si || (int)k == di) continue;
                if (!lineHitsBox(x1, y1, x2, y2, rects[k].x, rects[k].y, rects[k].w, rects[k].h)) continue;
                double wyc = rects[k].y + rects[k].h / 2.0;
                double t = (y2 != y1) ? (wyc - y1) / (y2 - y1) : 0.5;
                t = std::max(0.0, std::min(1.0, t));
                double wx = x1 + t * (x2 - x1);
                int bx = rects[k].x, bw = rects[k].w;
                int by = rects[k].y, bh = rects[k].h;
                // Shift perpendicular to the wire: horizontal-ish wire → move the
                // box vertically; vertical-ish wire → move it horizontally.
                double dxw = x2 - x1, dyw = y2 - y1;
                int newbx = bx, newby = by;
                if (std::abs(dxw) >= std::abs(dyw)) {
                    double wxc = bx + bw / 2.0;
                    double tw = (dxw != 0.0) ? (wxc - x1) / dxw : 0.5;
                    tw = std::max(0.0, std::min(1.0, tw));
                    double wy = y1 + tw * dyw;
                    int shiftUp   = static_cast<int>(std::ceil((by + bh + pad) - wy)); // >0 → move up
                    int shiftDown = static_cast<int>(std::ceil(wy + pad - by));        // >0 → move down
                    if (shiftUp > 0 && (shiftUp <= shiftDown || shiftDown <= 0))
                        newby = by - snapUp(shiftUp);
                    else if (shiftDown > 0)
                        newby = by + snapUp(shiftDown);
                } else {
                int shiftLeft  = static_cast<int>(std::ceil((bx + bw + pad) - wx)); // >0 → move left
                int shiftRight = static_cast<int>(std::ceil(wx + pad - bx));        // >0 → move right
                if (shiftLeft > 0 && (shiftLeft <= shiftRight || shiftRight <= 0))
                    newbx = bx - snapUp(shiftLeft);
                else if (shiftRight > 0)
                    newbx = bx + snapUp(shiftRight);
                }
                if (newbx != bx || newby != by) { rects[k].x = newbx; rects[k].y = newby; anyMove = true; totalMoved++; }
            }
        }
        if (!anyMove) break;

        for (size_t k = 0; k < objs.size(); ++k) {
            int ox = 0, oy = 0, ow = 0, oh = 0;
            pd::Interface::getObjectBounds(cnv, objs[k], &ox, &oy, &ow, &oh);
            if (rects[k].x != ox || rects[k].y != oy) pd::Interface::moveObject(cnv, objs[k], rects[k].x, rects[k].y);
        }
        canvas_dirty(cnv, 1);
    }
    return totalMoved;
}

// ── composeLayout — P4 role-based composition ───────────────────────────
// Arranges the canvas by cluster role (PRD_CONTEXT_LAYOUT_GUARD P4):
//   bus/mix cluster -> left edge column
//   synth cluster   -> one column per cluster (left->right), signal objects
//                      stacked top->bottom, controls/gui in a gutter above
// On-demand (like dagre/flow), never forced. Returns objects moved.
int MCPBridge::composeLayout(PluginProcessor* processor, t_canvas* cnv, const juce::String& canvasName, int pad, int snap)
{
    if (!processor || !cnv) return 0;
    if (snap < 1) snap = 1;

    std::vector<t_gobj*> objs;
    std::unordered_map<t_gobj*, int> idx;
    int i = 0;
    for (t_gobj* y = cnv->gl_list; y; y = y->g_next) { idx[y] = i++; objs.push_back(y); }
    int n = static_cast<int>(objs.size());
    if (n < 2) return 0;

    std::vector<juce::String> cls(n);
    std::vector<int> ox(n), oy(n), ow(n), oh(n);
    for (int k = 0; k < n; ++k) {
        pd::Interface::getObjectBounds(cnv, objs[k], &ox[k], &oy[k], &ow[k], &oh[k]);
        t_class* cl = pd_class(&objs[k]->g_pd);
        const char* c = cl ? class_getname(cl) : nullptr;
        cls[k] = c ? juce::String::fromUTF8(c) : juce::String("unknown");
    }

    // union-find over wires
    std::vector<int> parent(n);
    for (int k = 0; k < n; ++k) parent[k] = k;
    auto findRoot = [&](int a) { while (parent[a] != a) { parent[a] = parent[parent[a]]; a = parent[a]; } return a; };
    auto unite = [&](int a, int b) { int ra = findRoot(a), rb = findRoot(b); if (ra != rb) parent[ra] = rb; };
    t_linetraverser lt; t_outconnect* oc = nullptr;
    std::vector<std::pair<int, int>> edges;
    linetraverser_start(&lt, cnv);
    while ((oc = linetraverser_next_nosize(&lt))) {
        auto si = idx.find(&lt.tr_ob->ob_g);
        auto di = idx.find(&lt.tr_ob2->ob_g);
        if (si != idx.end() && di != idx.end()) { unite(si->second, di->second); edges.emplace_back(si->second, di->second); }
    }

    std::unordered_map<int, std::vector<int>> groups;
    for (int k = 0; k < n; ++k) groups[findRoot(k)].push_back(k);

    auto isSignal = [](const juce::String& c) {
        return c.endsWithChar('~') || c == "catch~" || c == "dac~" || c == "throw~" || c == "out~" || c == "pd" || c == "table";
    };
    auto isGui = [](const juce::String& c) {
        return c == "bng" || c == "tgl" || c == "hsl" || c == "vsl" || c == "hradio" || c == "vradio"
            || c == "numbox" || c == "nbx" || c == "floatatom" || c == "symbolatom" || c == "vu"
            || c == "knob" || c == "slider" || c == "radio" || c == "toggle";
    };
    auto isSynth = [](const juce::String& c) {
        return c == "osc~" || c == "phasor~" || c == "noise~" || c == "sig~" || c.startsWith("bl.")
            || c.startsWith("plaits") || c == "tabread4~" || c == "tabread~" || c == "tabplay~";
    };

    struct Cl { std::vector<int> members; juce::String role; int minx; };
    std::vector<Cl> clusters;
    for (auto& kv : groups) {
        Cl c; c.members = kv.second;
        bool bus = false, synth = false, sig = false, allGui = true;
        int mx = INT_MAX;
        for (int k : c.members) {
            const juce::String& cc = cls[k];
            // The master bus is catch~/dac~/out~ ONLY. throw~ is a voice SEND.
            if (cc == "catch~" || cc == "dac~" || cc == "out~") bus = true;
            if (isSynth(cc)) synth = true;
            if (isSignal(cc)) sig = true;
            if (!isGui(cc)) allGui = false;
            mx = std::min(mx, ox[k]);
        }
        c.role = bus ? "bus" : (synth ? "synth" : (allGui ? "gui" : (sig ? "signal" : "control")));
        c.minx = mx;
        clusters.push_back(c);
    }

    std::sort(clusters.begin(), clusters.end(), [](const Cl& a, const Cl& b) {
        if ((a.role == "bus") != (b.role == "bus")) return a.role == "bus";
        return a.minx < b.minx;
    });

    const int COL_W = 300;
    const int COL_X = 30;
    const int GUTTER_Y = 40;
    const int ROW_GAP = 60;
    const int SIGNAL_TOP = 160;

    int moved = 0;
    int col = 0;
    for (auto& c : clusters) {
        int cx = COL_X + col * COL_W;
        std::vector<int> ctrl, sigv;
        for (int k : c.members) {
            if (isSignal(cls[k])) sigv.push_back(k);
            else ctrl.push_back(k);
        }
        // controls/gui in the gutter, left→right, spaced by their width
        int gx = cx;
        for (int k : ctrl) {
            pd::Interface::moveObject(cnv, objs[k], gx, GUTTER_Y);
            moved++;
            gx += ow[k] + 20;
        }
        // signal objects stacked top→bottom in SIGNAL-FLOW order (topological:
        // sources first, then processors, then the send/sink), fallback to y.
        std::unordered_set<int> inC(sigv.begin(), sigv.end());
        std::unordered_map<int, int> indeg;
        for (int k : sigv) indeg[k] = 0;
        for (auto& e : edges) if (inC.count(e.first) && inC.count(e.second)) indeg[e.second]++;
        std::vector<int> order;
        std::vector<int> remaining = sigv;
        while (!remaining.empty()) {
            bool progress = false;
            for (auto it = remaining.begin(); it != remaining.end(); ) {
                if (indeg[*it] <= 0) {
                    int node = *it;
                    order.push_back(node);
                    for (auto& e : edges) if (e.first == node && inC.count(e.second)) indeg[e.second]--;
                    it = remaining.erase(it);
                    progress = true;
                } else ++it;
            }
            if (!progress) {
                std::sort(remaining.begin(), remaining.end(), [&](int a, int b) { return oy[a] < oy[b]; });
                order.insert(order.end(), remaining.begin(), remaining.end());
                break;
            }
        }
        int yy = SIGNAL_TOP;
        for (int k : order) {
            pd::Interface::moveObject(cnv, objs[k], cx, yy);
            moved++;
            yy += ROW_GAP;
        }
        col++;
    }

    if (moved > 0) canvas_dirty(cnv, 1);
    (void)pad; (void)snap;
    return moved;
}

// Network thread: decode (done by JUCE) and enqueue, nothing else (Plan 3 P3.4 S1).
void MCPBridge::oscMessageReceived(const juce::OSCMessage& message)
{
    commandWorker.post(Command { message, nullptr });
}

void MCPBridge::startCommandWorker()
{
    commandWorker.start([this](Command command) { runCommand(std::move(command)); });
}

void MCPBridge::runCommand(Command command)
{
    if (!command.work) {
        handleMessage(command.message);
        return;
    }
    if (!v2Router.begin(command.work->origin, v2NowMs()))
        return; // too late: answered rejected{deadline}, nothing run (the token still reports done)
    mcp::v2::WorkScope const scope(std::move(command.work)); // its end may be the request's "done"
    handleMessage(command.message);
}

bool MCPBridge::runInPdContext(CommandHandler handler, const juce::String& action, const juce::OSCMessage& msg)
{
    auto* mm = juce::MessageManager::getInstanceWithoutCreating();
    if (processor == nullptr || mm == nullptr || mm->isThisTheMessageThread())
        return false;
    auto const work = mcp::v2::captureWork(); // P4.1 S3: the handler replies for the same v2 request there
    if (!processor->getMcp()->pdWait([&] {
            mcp::v2::WorkScope const scope(work);
            (this->*handler)(action, msg);
        }, 5000))
        processor->logError("MCP bridge: " + msg.getAddressPattern().toString() + " was not run: the message thread was busy for 5 s");
    return true;
}

// Command worker: parse the address and dispatch through the command table.
void MCPBridge::handleMessage(const juce::OSCMessage& message)
{
    auto addr = message.getAddressPattern().toString();
    while (addr.startsWith("/")) addr = addr.substring(1);
    auto parts = juce::StringArray::fromTokens(addr, "/", "");
    parts.removeEmptyStrings();

    if (parts.isEmpty()) return;

    // Any inbound message means the MCP server is alive and talking to us.
    noteServerActivity();

    auto const domain = parts[0];

    auto const pathVerb = parts.size() > 1 ? parts[1] : juce::String();
    if (dispatchRegistered(domain, pathVerb, message))
        return;

    // Every verb of every domain is a table row (dispatchRegistered above); an unknown one is reported.
    replyUnknownVerb(domain, pathVerb, message);
}

void MCPBridge::oscBundleReceived(const juce::OSCBundle& bundle)
{
    for (auto const& elem : bundle) {
        if (elem.isMessage()) {
            oscMessageReceived(elem.getMessage());
        }
    }
}

// ─── Identity sidecar (<file>.mcpids.json), P3.5 S7 ─────────────────────────────────────────────────────────
// Written beside the .pd by BOTH save paths (the MCP save and plugdata's GUI save hook). Format v2:
//   {format:"MCP-IDENTITY", v:2, objectCount, pdHash, root:[{i,id,c}], sub:{<name>[#k]:{objectCount, ids:[{i,id,c}]}}}
// pdHash is the SHA-256 of the .pd bytes written beside it; c is each object's class (an abstraction's file name,
// "pd" for a subpatch); sub keys are the subpatch's name, "#k" for its k-th namesake in that canvas (k >= 2).
// v1 ({i,id} only, sub keyed by name) is still read. One applier for load_patch and open_patch validates:
// same hash -> every entry; a changed .pd (or v1) -> only entries whose index exists and whose class (v2)
// matches; the rest get fresh names (owner decision O2) and one console line says how many.

// The class recorded per entry (and checked on load).
static juce::String sidecarClassOf(t_gobj* g)
{
    if (!g) return {};
    if (pd_class(&g->g_pd) == canvas_class) {
        juce::String absName;
        return pd::getAbstractionFileName(g, absName) ? absName : juce::String("pd");
    }
    char const* name = class_getname(pd_class(&g->g_pd));
    return name ? juce::String::fromUTF8(name) : juce::String();
}

// Sub keys: the subpatch's name, "<name>#k" for its k-th namesake in the same canvas.
static std::vector<std::pair<juce::String, t_canvas*>> sidecarSubKeys(t_canvas* cnv)
{
    std::vector<std::pair<juce::String, t_canvas*>> keys;
    std::map<juce::String, int> seen;
    for (t_gobj* g = cnv->gl_list; g; g = g->g_next) {
        if (pd_class(&g->g_pd) != canvas_class) continue;
        auto* child = reinterpret_cast<t_canvas*>(g);
        if (!child->gl_name) continue;
        auto const name = juce::String::fromUTF8(child->gl_name->s_name);
        int const k = ++seen[name];
        keys.emplace_back(k == 1 ? name : name + "#" + juce::String(k), child);
    }
    return keys;
}

juce::String MCPBridge::sidecarPdHash(juce::File const& pdFile)
{
    if (!pdFile.existsAsFile()) return {};
    return juce::SHA256(pdFile).toHexString();
}

// buildIdentitySidecar: CALLER MUST HOLD sys_lock. pdHash is added by the caller once the .pd is on disk.
juce::var MCPBridge::buildIdentitySidecar(PluginProcessor* processor, t_canvas* cnv)
{
    if (!processor || !cnv) return {};
    auto& identity = processor->getMcp()->identity;

    auto buildIds = [&](t_canvas* c, int& count) -> juce::var {
        juce::Array<juce::var> arr;
        std::unordered_map<t_gobj*, juce::String> ptrToId;
        if (auto const* ids = identity.findCanvas(c))
            for (auto const& [id, ptr] : *ids)
                if (ptr && identity.valid(c, id)) ptrToId[ptr] = juce::String(id);
        count = 0;
        for (t_gobj* g = c->gl_list; g; g = g->g_next, ++count) {
            auto it = ptrToId.find(g);
            if (it == ptrToId.end()) continue;
            auto* o = new juce::DynamicObject();
            o->setProperty("i", count);
            o->setProperty("id", it->second);
            o->setProperty("c", sidecarClassOf(g));
            arr.add(juce::var(o));
        }
        return juce::var(arr);
    };

    auto* root = new juce::DynamicObject();
    root->setProperty("format", juce::String("MCP-IDENTITY"));
    root->setProperty("v", 2);
    int rootCount = 0;
    auto rootIds = buildIds(cnv, rootCount);
    root->setProperty("objectCount", rootCount);
    root->setProperty("root", rootIds);
    auto* subObj = new juce::DynamicObject();
    for (auto const& [key, child] : sidecarSubKeys(cnv)) {
        int childCount = 0;
        auto childIds = buildIds(child, childCount);
        if (childIds.getArray() == nullptr || childIds.getArray()->isEmpty()) continue;
        auto* entry = new juce::DynamicObject();
        entry->setProperty("objectCount", childCount);
        entry->setProperty("ids", childIds);
        subObj->setProperty(key, juce::var(entry));
    }
    root->setProperty("sub", juce::var(subObj));
    // P11.5 V24: a tab token that is not the file's default (a collision between open tabs gave it) travels with
    // the file, so the receivers built with it keep working after a reopen.
    if (auto const ns = processor->getMcp()->tabTokenToPersist(cnv); ns.isNotEmpty())
        root->setProperty("ns", ns);
    return juce::var(root);
}

juce::String MCPBridge::writeIdentitySidecarFile(juce::var sidecar, juce::File const& pdFile)
{
    if (auto* o = sidecar.getDynamicObject())
        o->setProperty("pdHash", sidecarPdHash(pdFile));
    else
        return "error: could not build identity sidecar";
    // replaceWithText writes a temp file and renames it: a crash leaves the old sidecar or the new one, never half.
    juce::File sidecarFile(pdFile.getFullPathName() + ".mcpids.json");
    if (!sidecarFile.replaceWithText(juce::JSON::toString(sidecar, true)))
        return "error: could not write " + sidecarFile.getFullPathName();
    return {};
}

juce::String MCPBridge::writeIdentitySidecar(PluginProcessor* processor, t_canvas* cnv,
                                             const juce::String& destFilePath)
{
    if (!processor || !cnv) return "error: canvas not found";
    juce::var sidecar;
    {
        McpHost::PdLockScope lock(*processor);
        sidecar = buildIdentitySidecar(processor, cnv);
    }
    return writeIdentitySidecarFile(sidecar, juce::File(destFilePath));
}

juce::var MCPBridge::readIdentitySidecar(juce::File const& pdFile, juce::String& note)
{
    juce::File sidecarFile(pdFile.getFullPathName() + ".mcpids.json");
    if (!sidecarFile.existsAsFile()) return {};
    auto const text = sidecarFile.loadFileAsString().trim();
    // JUCE's JSON parser returns the part it read of a truncated file: refuse anything that does not end the object.
    if (!text.endsWithChar('}')) {
        note = "ignored a truncated " + sidecarFile.getFileName();
        return {};
    }
    auto parsed = juce::JSON::parse(text);
    auto* o = parsed.getDynamicObject();
    if (!o || o->getProperty("format") != juce::String("MCP-IDENTITY")) {
        note = "ignored an unreadable " + sidecarFile.getFileName();
        return {};
    }
    if (static_cast<int>(o->getProperty("v")) >= 2 && !o->hasProperty("pdHash")) {
        note = "ignored " + sidecarFile.getFileName() + " (no file hash)";
        return {};
    }
    return parsed;
}

MCPBridge::SidecarStats MCPBridge::mcpApplyIdentitySidecar(PluginProcessor* processor, juce::DynamicObject* sidecarObj,
                                                         t_canvas* cnv, juce::File const& pdFile)
{
    SidecarStats stats;
    if (!processor || !sidecarObj || !cnv) return stats;
    auto& identity = processor->getMcp()->identity;
    int const version = sidecarObj->hasProperty("v") ? static_cast<int>(sidecarObj->getProperty("v")) : 1;
    stats.fileMatches = version >= 2 && sidecarObj->getProperty("pdHash").toString() == sidecarPdHash(pdFile);

    auto applyIds = [&](juce::var const& idArray, t_canvas* target) {
        auto const* arr = idArray.getArray();
        if (arr == nullptr) return;
        std::vector<t_gobj*> byIndex;
        for (t_gobj* g = target->gl_list; g; g = g->g_next) byIndex.push_back(g);
        std::vector<t_gobj*> rejected;
        for (auto const& v : *arr) {
            auto* o = v.getDynamicObject();
            if (!o) continue;
            auto const iv = o->getProperty("i");
            auto const id = o->getProperty("id").toString();
            if (id.isEmpty()) continue;
            double const di = (iv.isInt() || iv.isInt64() || iv.isDouble()) ? static_cast<double>(iv) : -1.0;
            if (!(di >= 0.0 && di < static_cast<double>(byIndex.size()))) { ++stats.renamed; continue; } // missing, non-finite or out of range
            int const i = static_cast<int>(di);
            t_gobj* g = byIndex[static_cast<size_t>(i)];
            // A v2 entry names its class: an edited .pd (another object at that index) keeps no stale name (O2).
            if (o->hasProperty("c") && o->getProperty("c").toString() != sidecarClassOf(g)) {
                rejected.push_back(g);
                continue;
            }
            if (identity.bind(target, id.toStdString(), g) == mcp::IdentityService::BindResult::Refused) {
                ++stats.skipped; // the id already names another live object (#38)
            } else {
                identity.clearOrigin(g); // P12a A1: a loaded object is never the AI's own
                ++stats.restored;
            }
        }
        for (t_gobj* g : rejected) { // fresh names for the objects whose saved name no longer fits
            identity.mint(target, g, McpHost::mintPrefix(g).toStdString());
            ++stats.renamed;
        }
    };

    identity.clearCanvas(cnv);
    applyIds(sidecarObj->getProperty("root"), cnv);
    if (auto* subObj = sidecarObj->getProperty("sub").getDynamicObject()) {
        for (auto const& [key, child] : sidecarSubKeys(cnv)) {
            auto entry = subObj->getProperty(juce::Identifier(key));
            if (entry.isVoid()) continue;
            identity.clearCanvas(child);
            // v2: {objectCount, ids}; v1: the array itself (keyed by name only)
            applyIds(entry.getDynamicObject() ? entry.getDynamicObject()->getProperty("ids") : entry, child);
        }
    }
    identity.bumpVersion(cnv);
    return stats;
}

// The console line of one sidecar apply (empty when all ids came back unchanged).
juce::String MCPBridge::sidecarReport(juce::File const& pdFile, SidecarStats const& stats, juce::String const& note)
{
    juce::String line;
    if (note.isNotEmpty())
        line = note;
    if (stats.renamed > 0 || stats.skipped > 0) {
        if (line.isNotEmpty()) line << "; ";
        line << pdFile.getFileName() << ": restored " << stats.restored << " names, gave " << stats.renamed
             << " objects fresh names (the patch changed since its names were saved)";
        if (stats.skipped > 0) line << ", skipped " << stats.skipped << " names already in use";
    }
    return line.isEmpty() ? line : "MCP identity: " + line;
}

void MCPBridge::advanceSequencer(int blockSize)
{
    double const sampleRate = (processor && processor->getSampleRate() > 0.0) ? processor->getSampleRate() : 44100.0;

    {
    juce::ScopedTryLock const sl(seqLock); // P3.4 S6: never wait; a busy block fires one sub-block later
    if (!sl.isLocked()) {
        flushSeqFires(); // fires collected earlier still go out
        return;
    }
    for (auto& job : seqJobs) {
        if (!job.active) continue;

        // Free jobs advance their own sample counter; locked jobs read the transport.
        job.jobSampleCounter += blockSize;
        int64_t const pos = job.syncToClock
            ? transport.sampleCounter.load(std::memory_order_relaxed)
            : job.jobSampleCounter;

        if (job.nextStepSample < 0)
            job.nextStepSample = pos;  // first tick: anchor to now

        double const effBpm = job.bpm * (1.0 + job.drift / 100.0);
        double const stepSamples = sampleRate * 60.0 / (effBpm * job.subdivision);

        int guard = 0;
        while (job.nextStepSample <= pos && guard++ < 64) {
            // Fire every non-rest step value across all tracks for this step.
            for (auto const& track : job.tracks) {
                if (track.steps.empty()) continue;
                int const ti = job.stepIndex % (int)track.steps.size();
                float const val = track.steps[ti];
                if (val == 0.0f) continue;
                enqueueSeqFire(track.isBang, track.sym, val);
            }

            job.stepIndex = (job.stepIndex + 1) % job.patternLength;

            double len = stepSamples;
            if (job.swing > 0.0f && (job.stepIndex % 2) == 1)
                len += stepSamples * job.swing * 0.5;
            job.nextStepSample += (int64_t)len;
        }
    }
    }
    flushSeqFires();
}

void MCPBridge::enqueueSeqFire(bool isBang, t_symbol* sym, float value)
{
    if (sym == nullptr)
        return;
    if (seqPendingCount >= kMaxSeqFires) {
        seqFiresDropped.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    seqPendingFires[static_cast<size_t>(seqPendingCount++)] = { sym, value, isBang };
}

// Audio thread, after a Pd sub-block: send the collected step fires before the next performDSP (where the
// old functionQueue route ran them), under the Pd lock. If another thread holds it, wait: it is the same lock
// libpd_process_raw takes for the next sub-block a moment later, so this adds no new kind of stall, and the
// steps stay block-accurate (S6 deferred them instead and lost up to two blocks under GUI load, S8 gate).
// That one wait is deliberately not counted by the realtime guard.
void MCPBridge::flushSeqFires()
{
    if (seqPendingCount == 0 || processor == nullptr)
        return;
    auto const& pdLock = processor->audioLock;
    if (!pdLock.tryEnter()) {
        mcp::rt::Pause const sameWaitAsPerformDsp;
        pdLock.enter();
    }
    mcp::rt::Pause const patchWork; // what the patch does with the message is not the bridge's (realtime guard)
    for (int i = 0; i < seqPendingCount; ++i) {
        auto const& f = seqPendingFires[static_cast<size_t>(i)];
        if (auto* target = f.sym->s_thing) {
            if (f.isBang)
                pd_bang(target);
            else
                pd_float(target, f.value);
        }
    }
    seqPendingCount = 0;
    pdLock.exit();
}

void MCPBridge::audioTick()
{
    probeManager.audioTick();

    // Advance the native transport clock — one PD block per call, so the running
    // sample counter gives sample-accurate bar/beat/step position.
    int const blockSize = pd::Instance::getBlockSize();
    if (blockSize > 0) {
        if (transport.running.load(std::memory_order_relaxed))
            transport.sampleCounter.fetch_add(blockSize, std::memory_order_relaxed);
        advanceSequencer(blockSize);
    }
}

float estimateFrequency(const float* buf, int n, float sampleRate)
{
    if (!buf || n < 128 || sampleRate <= 0.0f) return 0.0f;

    int minLag = std::max(2, static_cast<int>(sampleRate / 4000.0f));  // max freq 4kHz
    int maxLag = std::min(n / 2, static_cast<int>(sampleRate / 40.0f));  // min freq 40Hz

    if (minLag >= maxLag) return 0.0f;

    std::vector<float> corrs(maxLag + 1, 0.0f);

    for (int lag = minLag; lag <= maxLag; lag++) {
        float sumCross = 0.0f;
        float sumSq0 = 0.0f;
        float sumSqLag = 0.0f;
        int count = n - lag;
        for (int i = 0; i < count; i++) {
            float a = buf[i];
            float b = buf[i + lag];
            sumCross += a * b;
            sumSq0 += a * a;
            sumSqLag += b * b;
        }
        float denom = std::sqrt(sumSq0 * sumSqLag);
        if (denom > 1e-6f) {
            corrs[lag] = sumCross / denom;
        }
    }

    int peakLag = 0;
    for (int lag = minLag + 1; lag < maxLag; lag++) {
        if (corrs[lag] > 0.75f && corrs[lag] >= corrs[lag - 1] && corrs[lag] >= corrs[lag + 1]) {
            peakLag = lag;
            break;
        }
    }

    if (peakLag > 0) {
        float alpha = corrs[peakLag - 1];
        float beta = corrs[peakLag];
        float gamma = corrs[peakLag + 1];
        float denom = (alpha - 2.0f * beta + gamma);
        float delta = (std::abs(denom) > 1e-9f) ? (0.5f * (alpha - gamma) / denom) : 0.0f;
        float trueLag = static_cast<float>(peakLag) + delta;
        return (trueLag > 0.0f) ? (sampleRate / trueLag) : 0.0f;
    }

    return 0.0f;
}

// ── Precision pitch: YIN (de Cheveigné & Kawahara, 2002) ─────────────────────
// Far fewer octave errors than FFT-peak picking. The voice-take lane reads from ~55 Hz up; the implementation is
// shared with the armed spectral body pitch (estimatePitchYinRange, MCPBridgeSpectral.cpp, P11 V7).
static float estimatePitchYIN(const float* buf, int n, float sampleRate, float& outConfidence)
{
    return estimatePitchYinRange(buf, n, sampleRate, 55.0f, 0.0f, outConfidence);
}

void MCPBridge::voiceInputTick(float const* inputSamples, int numSamples)
{
    if (!inputSamples || numSamples <= 0) return;

    // Track input peak for live UI meter
    float maxSample = 0.0f;
    for (int i = 0; i < numSamples; ++i) {
        float const s = std::abs(inputSamples[i]);
        if (s > maxSample) maxSample = s;
    }
    float const prevLevel = voiceLiveLevel.load(std::memory_order_relaxed);
    float const newLevel = (maxSample > prevLevel) ? maxSample : (prevLevel * 0.88f + maxSample * 0.12f);
    voiceLiveLevel.store(newLevel, std::memory_order_relaxed);

    if (!voiceCapturing.load(std::memory_order_relaxed))
        return;

    int const writePos = voiceCaptureWritePos.load(std::memory_order_relaxed);
    int const maxSamples = static_cast<int>(voiceCaptureBuffer.size());
    if (writePos + numSamples > maxSamples) {
        // Buffer full = auto-stop. Hand staging to the SAME terminal path as a
        // manual stop. Do NOT pre-clear voiceCapturing here: the old code
        // cleared it first, so stopVoiceCaptureAndAnalyze()'s own
        // exchange(false) early-returned and the take vanished unstaged.
        if (voiceCapturing.exchange(false, std::memory_order_acq_rel))
            voiceAnalyzePending.store(true, std::memory_order_release); // P3.4 S6: the timer analyses it
        return;
    }

    std::memcpy(voiceCaptureBuffer.data() + writePos, inputSamples, static_cast<size_t>(numSamples) * sizeof(float));
    voiceCaptureWritePos.store(writePos + numSamples, std::memory_order_release);
}

void MCPBridge::startVoiceCapture(int maxSeconds, int mode)
{
    // NEVER re-open the audio device here. setAudioDeviceSetup() can BLOCK the
    // message thread on flaky hardware (e.g. the ALC298 mic-jack bug) and freeze
    // the whole UI. Capture from whatever input the device already provides;
    // the watchdog reports clearly when nothing arrives.
    if (auto* dm = ProjectInfo::getDeviceManager()) {
        if (dm->getAudioDeviceSetup().inputChannels.isZero()) {
            sendConsoleLog("MCP: audio device has no input channels - enable an input in Audio settings", false);
        }
    }

    int const sr = processor ? static_cast<int>(processor->getSampleRate()) : 48000;
    int const neededSamples = juce::jlimit(48000, 48000 * 70, sr * maxSeconds);
    if (static_cast<int>(voiceCaptureBuffer.size()) < neededSamples)
        voiceCaptureBuffer.resize(neededSamples, 0.0f);

    voiceCaptureWritePos.store(0, std::memory_order_release);
    voiceLiveLevel.store(0.0f, std::memory_order_release);
    voiceCaptureMode.store(mode, std::memory_order_release);
    voiceCapturing.store(true, std::memory_order_release);
    if (!isTimerRunning())
        startTimer(15); // P3.4 S6: the timer runs the analysis when the buffer fills
    if (mode == 1)
        sendConsoleLog("MCP: Recording MELODY - sing! (tap the mic again to stop)", false);
    else if (mode == 2)
        sendConsoleLog("MCP: Recording BEAT - beatbox! (tap the drum again to stop)", false);
    else
        sendConsoleLog("MCP: Voice recording started (hum melody or beatbox)", false);

    // Watchdog: the buffer auto-stops+analyzes once filled, but if NO input
    // samples ever arrive (mic muted / input device not running) it would hang
    // forever. After 1.6s with the write head still at 0, say exactly what's
    // wrong and release the capture — never a silent hang.
    juce::Timer::callAfterDelay(1600, [this] {
        if (voiceCapturing.load(std::memory_order_relaxed) &&
            voiceCaptureWritePos.load(std::memory_order_relaxed) == 0) {
            voiceCapturing.store(false, std::memory_order_relaxed);
            sendConsoleLog("MCP: No microphone input detected - check the audio input device", true);
            sendReply("/pd/voice/event",
                      "{\"status\":\"no_input\",\"message\":\"No microphone input detected - check the audio input device (mic muted / input not running)\"}");
        }
    });
}

juce::String MCPBridge::getPlayingVoiceTakeId()
{
    juce::ScopedLock sl(previewLock);
    return previewTakeId;
}

void MCPBridge::stopVoiceTake()
{
    juce::ScopedLock sl(previewLock);
    if (previewTransport) previewTransport->stop();
    if (previewPlayer) {
        previewPlayer->setSource(nullptr);
        if (auto* dm = ProjectInfo::getDeviceManager()) dm->removeAudioCallback(previewPlayer.get());
    }
    previewTransport.reset();
    previewPlayer.reset();
    previewTakeId.clear();
}

void MCPBridge::playVoiceTake(const juce::String& takeId, const juce::String& wavPath)
{
    // Toggle: tapping the playing chip's ▶ stops it.
    if (getPlayingVoiceTakeId() == takeId) {
        stopVoiceTake();
        return;
    }
    stopMidiTake();

    auto* dm = ProjectInfo::getDeviceManager();
    if (!dm) return;
    juce::File const wav(wavPath);
    if (!wav.existsAsFile()) return;

    if (!previewFormatManager) {
        previewFormatManager = std::make_unique<juce::AudioFormatManager>();
        previewFormatManager->registerBasicFormats();
    }
    std::unique_ptr<juce::AudioFormatReader> reader(previewFormatManager->createReaderFor(wav));
    if (!reader) return;

    stopVoiceTake();

    juce::ScopedLock sl(previewLock);
    previewTransport = std::make_unique<juce::AudioTransportSource>();
    previewTransport->setSource(new juce::AudioFormatReaderSource(reader.release(), true));
    // P9 round 1: the take's own device callback ends with the output ceiling's clamp (Mcp/McpCeilingPlayer.h).
    if (processor)
        previewPlayer = std::make_unique<mcp::CeilingSourcePlayer>(processor->getMcp()->session.outputCeiling);
    else
        previewPlayer = std::make_unique<juce::AudioSourcePlayer>();
    previewPlayer->setSource(previewTransport.get());

    double const sr = dm->getCurrentAudioDevice() ? dm->getCurrentAudioDevice()->getCurrentSampleRate() : 48000.0;
    int const bs = dm->getCurrentAudioDevice() ? dm->getCurrentAudioDevice()->getCurrentBufferSizeSamples() : 512;
    previewTransport->prepareToPlay(bs, sr);
    dm->addAudioCallback(previewPlayer.get());
    previewTransport->start();
    previewTakeId = takeId;

    double const lengthSec = previewTransport->getLengthInSeconds();
    juce::Timer::callAfterDelay(static_cast<int>((lengthSec + 0.15) * 1000.0), [this, takeId] {
        if (getPlayingVoiceTakeId() == takeId) stopVoiceTake();
    });
}

void MCPBridge::stopVoiceCaptureAndAnalyze()
{
    if (!voiceCapturing.exchange(false))
        return;
    analyzeCapturedVoice();
}

void MCPBridge::analyzeCapturedVoice()
{
    int const totalSamples = voiceCaptureWritePos.load(std::memory_order_acquire);
    if (totalSamples < 2048) {
        sendConsoleLog("MCP: Voice recording too short (<50ms)", false);
        return;
    }

    double const sampleRate = processor ? processor->getSampleRate() : 48000.0;
    int const declaredMode = voiceCaptureMode.exchange(0, std::memory_order_acq_rel);
    sendConsoleLog("MCP: Analyzing voice take (" + juce::String(totalSamples) + " samples)...", false);

    runJob([this, totalSamples, sampleRate, declaredMode] { // P3.4 S8: owned, joined at shutdown
        parseVoiceBufferToJson(voiceCaptureBuffer.data(), totalSamples, sampleRate, declaredMode);
    });
}

// ── MIDI Melodic-Intent Capture ──────────────────────────────────────────────
// The artist plays a MIDI keyboard; we log EXACT note events (no transcription:
// no YIN, no octave referee, no tuning guesswork). Monitor-through is handled by
// the app's normal MIDI path (Pd [notein]); this only records + stages.
void MCPBridge::startMidiCapture(int maxSeconds, const juce::String& voiceBinding)
{
    if (midiCapturing.load(std::memory_order_relaxed)) return;

    juce::ScopedLock sl(midiCaptureLock);
    midiCaptureEvents.clear();
    MidiRawEvent stale;
    while (midiCaptureRing.try_dequeue(stale)) { }
    midiCaptureDropped.store(0, std::memory_order_relaxed);
    midiCaptureAutoStopPending.store(false, std::memory_order_relaxed);
    midiCapturing.store(false, std::memory_order_relaxed);
    if (!isTimerRunning())
        startTimer(15); // P3.4 S6: the timer pairs the ring's events and acts on auto-stop

    int const sr = processor ? static_cast<int>(processor->getSampleRate()) : 48000;
    midiCaptureSamples.store(0, std::memory_order_release);
    midiCaptureMaxSamples.store(sr * juce::jlimit(1, 300, maxSeconds), std::memory_order_release);
    midiCaptureVoice = voiceBinding.isEmpty() ? juce::String("canvas") : voiceBinding;
    midiCaptureStartBpm = transport.running.load() ? static_cast<int>(transport.bpm.load()) : 0;

    // Reset Option B monitor voices
    for (auto& v : monitorVoices) {
        v.active = false;
        v.pitch = -1;
        v.env = 0.0f;
    }

    midiCapturing.store(true, std::memory_order_release);

    sendConsoleLog("MCP: Recording MIDI - play! (tap again to stop)", false);
    sendReply("/pd/midi/event", "{\"status\":\"armed\",\"voice\":\"" + jsonEscape(midiCaptureVoice) + "\"}");
}

void MCPBridge::midiInputTick(const juce::MidiBuffer& midi, int numSamples, juce::AudioBuffer<float>* audioBuffer, double sampleRate)
{
    bool const capturing = midiCapturing.load(std::memory_order_acquire);
    bool const playing = midiPlaying.load(std::memory_order_acquire);
    if (!capturing && !playing) return;

    double const effectiveSr = (sampleRate > 1000.0) ? sampleRate : 48000.0;

    // ── 1. Recording Live Input ──────────────────────────────
    // P3.4 S6: raw events into a preallocated ring (no lock, no allocation); the timer pairs them.
    if (capturing) {
        juce::int64 const blockStart = midiCaptureSamples.fetch_add(numSamples, std::memory_order_acq_rel);
        int const maxSamples = midiCaptureMaxSamples.load(std::memory_order_relaxed);

        for (auto const meta : midi) {
            auto const msg = meta.getMessage();
            if (msg.isNoteOn() || msg.isNoteOff()) {
                MidiRawEvent const raw { msg.isNoteOn(), msg.getNoteNumber(), msg.getVelocity(), msg.getChannel(),
                                         blockStart + meta.samplePosition };
                if (!midiCaptureRing.try_enqueue(raw))
                    midiCaptureDropped.fetch_add(1, std::memory_order_relaxed);
            }

            if (msg.isNoteOn()) {
                // Option B: Auto-Monitor-Through voice allocation for immediate auditory feedback
                if (monitorThroughEnabled.load(std::memory_order_relaxed)) {
                    int voiceIdx = -1;
                    float lowestEnv = 100.0f;
                    for (int i = 0; i < kMaxMonitorVoices; ++i) {
                        if (!monitorVoices[i].active) {
                            voiceIdx = i;
                            break;
                        }
                        if (monitorVoices[i].env < lowestEnv) {
                            lowestEnv = monitorVoices[i].env;
                            voiceIdx = i;
                        }
                    }
                    if (voiceIdx >= 0) {
                        auto& v = monitorVoices[voiceIdx];
                        v.pitch = msg.getNoteNumber();
                        v.velocity = static_cast<float>(msg.getVelocity()) / 127.0f;
                        float const freq = 440.0f * std::pow(2.0f, static_cast<float>(v.pitch - 69) / 12.0f);
                        v.phaseInc = static_cast<float>(2.0 * juce::MathConstants<double>::pi * freq / effectiveSr);
                        v.phase = 0.0f;
                        v.env = v.velocity;
                        v.active = true;
                        v.released = false;
                    }
                }
            } else if (msg.isNoteOff()) {
                if (monitorThroughEnabled.load(std::memory_order_relaxed)) {
                    for (int i = 0; i < kMaxMonitorVoices; ++i) {
                        if (monitorVoices[i].active && monitorVoices[i].pitch == msg.getNoteNumber()) {
                            monitorVoices[i].released = true;
                        }
                    }
                }
            }
        }

        if (blockStart >= maxSamples)
            midiCaptureAutoStopPending.store(true, std::memory_order_release); // the timer stops and stages
    }

    // ── 2. Playback of Staged Take ───────────────────────────
    if (playing) {
        juce::int64 const pStart = midiPlaybackPos.fetch_add(numSamples, std::memory_order_acq_rel);
        juce::int64 const pEnd = pStart + numSamples;
        juce::int64 const totalEnd = midiPlaybackEndSample.load(std::memory_order_relaxed);

        // P3.4 S6: never wait for the take's writer (it fills the notes before setting midiPlaying).
        juce::ScopedTryLock const sl(midiPlaybackLock);
        if (sl.isLocked()) {
            for (auto const& pn : midiPlaybackNotes) {
                // Note-on within this block
                if (pn.startSample >= pStart && pn.startSample < pEnd) {
                    int voiceIdx = -1;
                    float lowestEnv = 100.0f;
                    for (int i = 0; i < kMaxMonitorVoices; ++i) {
                        if (!monitorVoices[i].active) {
                            voiceIdx = i;
                            break;
                        }
                        if (monitorVoices[i].env < lowestEnv) {
                            lowestEnv = monitorVoices[i].env;
                            voiceIdx = i;
                        }
                    }
                    if (voiceIdx >= 0) {
                        auto& v = monitorVoices[voiceIdx];
                        v.pitch = pn.pitch;
                        v.velocity = pn.velocity;
                        float const freq = 440.0f * std::pow(2.0f, static_cast<float>(v.pitch - 69) / 12.0f);
                        v.phaseInc = static_cast<float>(2.0 * juce::MathConstants<double>::pi * freq / effectiveSr);
                        v.phase = 0.0f;
                        v.env = v.velocity;
                        v.active = true;
                        v.released = false;
                    }
                }
                // Note-off within this block
                if (pn.endSample >= pStart && pn.endSample < pEnd) {
                    for (int i = 0; i < kMaxMonitorVoices; ++i) {
                        if (monitorVoices[i].active && monitorVoices[i].pitch == pn.pitch) {
                            monitorVoices[i].released = true;
                        }
                    }
                }
            }
        }

        // P3.4 S6: past the end nothing more sounds; the callAfterDelay set in startMidiTake stops the take
        // (the audio thread used to callAsync stopMidiTake on every block after the end until it landed).
        ignoreUnused(totalEnd);
    }

    // ── 3. Synth Audio Generation (Warm EPiano on Blank Canvas) ──
    if (audioBuffer != nullptr && monitorThroughEnabled.load(std::memory_order_relaxed)) {
        float patchRms = 0.0f;
        if (audioBuffer->getNumChannels() > 0 && numSamples > 0) {
            patchRms = audioBuffer->getRMSLevel(0, 0, numSamples);
        }
        // If the patch is already sounding (> 0.02, ~ -34dB), duck monitor tone to avoid clashing
        float const monitorGain = (patchRms > 0.02f) ? 0.0f : 0.16f;

        if (monitorGain > 0.0f) {
            int const numChannels = audioBuffer->getNumChannels();
            for (int s = 0; s < numSamples; ++s) {
                float sampleSum = 0.0f;
                for (int i = 0; i < kMaxMonitorVoices; ++i) {
                    auto& v = monitorVoices[i];
                    if (!v.active) continue;

                    v.phase += v.phaseInc;
                    if (v.phase >= juce::MathConstants<float>::twoPi)
                        v.phase -= juce::MathConstants<float>::twoPi;

                    // Warm electric piano tone: fundamental + 22% 2nd harmonic + 6% 3rd harmonic
                    float const wave = std::sin(v.phase) + 0.22f * std::sin(2.0f * v.phase) + 0.06f * std::sin(3.0f * v.phase);
                    sampleSum += wave * v.env;

                    if (v.released) {
                        v.env *= 0.9993f; // ~300ms release tail
                        if (v.env < 0.0005f) {
                            v.active = false;
                        }
                    } else {
                        v.env *= 0.99996f; // natural acoustic decay
                    }
                }

                float const out = sampleSum * monitorGain;
                for (int ch = 0; ch < numChannels; ++ch) {
                    audioBuffer->addSample(ch, s, out);
                }
            }
        }
    }
}

int MCPBridge::getMidiCaptureNoteCount() const
{
    auto* self = const_cast<MCPBridge*>(this);
    juce::ScopedLock sl(self->midiCaptureLock);
    self->drainMidiCaptureRing();
    return static_cast<int>(midiCaptureEvents.size());
}

// Pairs the raw on/off events the audio thread queued (P3.4 S6). Caller holds midiCaptureLock. A note-off
// closes the newest open note of its pitch, as the audio thread used to do in place.
void MCPBridge::drainMidiCaptureRing()
{
    double const sr = (processor && processor->getSampleRate() > 1000.0) ? processor->getSampleRate() : 48000.0;
    MidiRawEvent raw;
    while (midiCaptureRing.try_dequeue(raw)) {
        if (raw.on) {
            MidiNoteEvent e;
            e.pitch = raw.pitch;
            e.velocity = raw.velocity;
            e.channel = raw.channel;
            e.sampleTime = raw.sampleTime;
            midiCaptureEvents.push_back(e);
        } else {
            for (auto it = midiCaptureEvents.rbegin(); it != midiCaptureEvents.rend(); ++it) {
                if (!it->closed && it->pitch == raw.pitch) {
                    it->closed = true;
                    it->durationSec = static_cast<double>(raw.sampleTime - it->sampleTime) / sr;
                    break;
                }
            }
        }
    }
}

void MCPBridge::stopMidiCaptureAndStage()
{
    if (!midiCapturing.exchange(false)) return;

    // Silence all Option B monitor voices
    for (auto& v : monitorVoices) {
        v.active = false;
        v.pitch = -1;
        v.env = 0.0f;
    }

    // Grab a snapshot of the events (audio thread may still be logging; it stops
    // because midiCapturing is now false).
    std::vector<MidiNoteEvent> events;
    {
        juce::ScopedLock sl(midiCaptureLock);
        drainMidiCaptureRing();
        events = midiCaptureEvents;
        midiCaptureEvents.clear();
    }

    if (events.size() < 1) {
        sendConsoleLog("MCP: MIDI recording empty", false);
        sendReply("/pd/midi/event", "{\"status\":\"empty\"}");
        return;
    }

    // Close any still-open notes at "now".
    double const sr = processor ? processor->getSampleRate() : 48000.0;
    for (auto& e : events) {
        if (!e.closed) {
            e.durationSec = juce::jmax(0.05, (midiCaptureSamples.load() - e.sampleTime) / sr);
        }
    }

    double const captureStartSample = static_cast<double>(events.front().sampleTime);
    double const captureEndSample = [&] {
        double mx = 0.0;
        for (auto const& e : events) mx = juce::jmax(mx, static_cast<double>(e.sampleTime) + e.durationSec * sr);
        return mx;
    }();
    double const durationSec = juce::jmax(0.1, (captureEndSample - captureStartSample) / sr);

    juce::Array<juce::var> notesArray;
    for (auto const& e : events) {
        auto* noteObj = new juce::DynamicObject();
        noteObj->setProperty("pitch", e.pitch);
        noteObj->setProperty("start", (e.sampleTime - captureStartSample) / sr);
        noteObj->setProperty("duration", e.durationSec);
        noteObj->setProperty("vel", e.velocity);
        notesArray.add(juce::var(noteObj));
    }

    auto* root = new juce::DynamicObject();
    juce::String const takeId = "midi_" + juce::String(juce::Time::getCurrentTime().toMilliseconds());
    root->setProperty("id", takeId);
    root->setProperty("mode", "midi");
    root->setProperty("bpm", midiCaptureStartBpm);
    root->setProperty("durationSec", durationSec);
    root->setProperty("voice", midiCaptureVoice);
    root->setProperty("noteCount", static_cast<int>(events.size()));
    root->setProperty("notes", notesArray);
    juce::String const jsonStr = juce::JSON::toString(juce::var(root));

    // P11: no file write here. The take goes to the TS in the /pd/midi/event reply below, and the TS persists it
    // (midi-take.json in its data dir); the bridge wrote a hard-coded developer path before.

    // Register as a first-class moodboard artifact.
    McpSession::McpMidiTake take;
    take.id = takeId;
    take.json = jsonStr;
    take.voice = midiCaptureVoice;
    take.bpm = midiCaptureStartBpm;
    take.noteCount = static_cast<int>(events.size());
    take.durationSec = durationSec;
    take.visible = true;
    if (processor) processor->getMcp()->session.addMcpMidiTake(std::move(take));

    sendReply("/pd/midi/event", jsonStr);
    sendConsoleLog("MCP: MIDI take staged -> " + takeId + " (" + juce::String(events.size())
                   + " notes, voice: " + midiCaptureVoice + ")", false);
}


void MCPBridge::playMidiTake(const juce::String& takeId, const juce::String& jsonStr)
{
    if (getPlayingMidiTakeId() == takeId) {
        stopMidiTake();
        return;
    }

    stopMidiTake();
    stopVoiceTake();

    auto parsed = juce::JSON::parse(jsonStr);
    if (!parsed.isObject()) return;

    auto* root = parsed.getDynamicObject();
    if (!root) return;

    auto notesVar = root->getProperty("notes");
    if (!notesVar.isArray()) return;

    auto* notesArr = notesVar.getArray();
    if (!notesArr || notesArr->isEmpty()) return;

    double const sr = processor ? processor->getSampleRate() : 48000.0;
    double const durationSec = static_cast<double>(root->getProperty("durationSec"));

    std::vector<MidiPlaybackNote> notes;
    for (auto const& n : *notesArr) {
        if (!n.isObject()) continue;
        auto* no = n.getDynamicObject();
        if (!no) continue;

        MidiPlaybackNote pn;
        pn.pitch = static_cast<int>(no->getProperty("pitch"));
        double const startSec = static_cast<double>(no->getProperty("start"));
        double const durSec = static_cast<double>(no->getProperty("duration"));
        int const vel = static_cast<int>(no->getProperty("vel"));

        pn.velocity = (vel > 0) ? (static_cast<float>(vel) / 127.0f) : 0.8f;
        pn.startSample = static_cast<juce::int64>(startSec * sr);
        pn.endSample = pn.startSample + static_cast<juce::int64>(juce::jmax(0.05, durSec) * sr);
        notes.push_back(pn);
    }

    if (notes.empty()) return;

    // Reset monitor voices
    for (auto& v : monitorVoices) {
        v.active = false;
        v.pitch = -1;
        v.env = 0.0f;
    }

    {
        juce::ScopedLock sl(midiPlaybackLock);
        midiPlaybackNotes = std::move(notes);
        midiPlaybackPos.store(0, std::memory_order_release);
        midiPlaybackEndSample.store(static_cast<juce::int64>((durationSec + 0.3) * sr), std::memory_order_release);
        playingMidiTakeId = takeId;
        midiPlaying.store(true, std::memory_order_release);
    }

    juce::Timer::callAfterDelay(static_cast<int>((durationSec + 0.4) * 1000.0), [this, takeId] {
        if (getPlayingMidiTakeId() == takeId) {
            stopMidiTake();
        }
    });

    sendConsoleLog("MCP: Auditioning MIDI take -> " + takeId, false);
}

void MCPBridge::stopMidiTake()
{
    if (!midiPlaying.exchange(false)) {
        playingMidiTakeId.clear();
        return;
    }
    playingMidiTakeId.clear();

    for (auto& v : monitorVoices) {
        v.active = false;
        v.pitch = -1;
        v.env = 0.0f;
    }

    if (processor) {
        // P3.4 S3: the caller may be a timer, the audio-side stop path or the command worker.
        postMessage([p = processor] { p->getMcp()->gui().repaintAll(); });
    }
}

void MCPBridge::parseVoiceBufferToJson(float const* buffer, int totalSamples, double sampleRate, int forcedMode)
{
    if (!buffer || totalSamples < 1024 || sampleRate <= 0.0) return;

    int const N = 1024;
    int const HOP = 512;
    int const numFrames = (totalSamples - N) / HOP;
    if (numFrames <= 0) return;

    // Global stats pass
    double sumSq = 0.0;
    float globalPeak = 0.0f;
    for (int i = 0; i < totalSamples; ++i) {
        float const s = std::abs(buffer[i]);
        sumSq += static_cast<double>(buffer[i] * buffer[i]);
        if (s > globalPeak) globalPeak = s;
    }
    float const globalRms = static_cast<float>(std::sqrt(sumSq / totalSamples));

    if (globalRms < 0.001f) {
        auto* rep = new juce::DynamicObject();
        rep->setProperty("status", "silent");
        rep->setProperty("rms", globalRms);
        rep->setProperty("message", "No audio detected from microphone");
        juce::String const jsonStr = juce::JSON::toString(juce::var(rep));
        sendReply("/pd/voice/event", jsonStr); // P11: the TS persists voice-take.json from this reply
        sendConsoleLog("MCP: Voice recording silent (RMS: " + juce::String(globalRms, 4) + ")", true);
        return;
    }

    std::vector<float> frameRms(numFrames, 0.0f);
    std::vector<float> framePitch(numFrames, 0.0f);
    std::vector<float> frameCentroid(numFrames, 0.0f);
    std::vector<float> frameFlatness(numFrames, 0.0f);
    std::vector<float> frameConf(numFrames, 0.0f);

    for (int f = 0; f < numFrames; ++f) {
        float const* framePtr = buffer + f * HOP;
        double frameSumSq = 0.0;
        for (int i = 0; i < N; ++i) {
            frameSumSq += static_cast<double>(framePtr[i] * framePtr[i]);
        }
        frameRms[f] = static_cast<float>(std::sqrt(frameSumSq / N));

        auto specVar = spectralVarFromSamples(framePtr, N, sampleRate);
        if (auto* specObj = specVar.getDynamicObject()) {
            frameCentroid[f] = static_cast<float>(specObj->getProperty("spectralCentroid"));
            frameFlatness[f] = static_cast<float>(specObj->getProperty("spectralFlatness"));
        }
        if (forcedMode == 1) {
            // Declared melody → precision lane: YIN + per-frame confidence.
            framePitch[f] = estimatePitchYIN(framePtr, N, static_cast<float>(sampleRate), frameConf[f]);
        } else {
            framePitch[f] = estimateFrequency(framePtr, N, static_cast<float>(sampleRate));
        }
    }

    // Adaptive noise/onset thresholds relative to recording
    float const rmsFloor = std::max(0.003f, globalRms * 0.20f);
    float const diffFloor = std::max(0.003f, globalRms * 0.15f);

    // Onset detection (transient / energy jump)
    struct OnsetHit {
        double timeSec;
        float velocity;
        float centroid;
        juce::String type;
    };
    std::vector<OnsetHit> hits;

    for (int f = 1; f < numFrames; ++f) {
        float const diff = frameRms[f] - frameRms[f - 1];
        if (diff > diffFloor && frameRms[f] > rmsFloor) {
            double const t = (f * HOP) / sampleRate;
            if (hits.empty() || (t - hits.back().timeSec > 0.08)) {
                OnsetHit h;
                h.timeSec = t;
                h.velocity = juce::jlimit(0.1f, 1.0f, (frameRms[f] / std::max(0.01f, globalPeak)) * 1.2f);
                h.centroid = frameCentroid[f];
                if (h.centroid < 450.0f)
                    h.type = "kick";
                else if (h.centroid > 2600.0f && frameFlatness[f] > 0.20f)
                    h.type = "hat";
                else
                    h.type = "snare";
                hits.push_back(h);
            }
        }
    }

    // Melodic note segmentation
    struct MelodicNote {
        int midiNote;
        float freqHz;
        double startSec;
        double durationSec;
        float velocity;
        float conf = 0.0f;
        bool onsetAttack = false;
    };
    std::vector<MelodicNote> notes;

    if (forcedMode == 1) {
        // ── Precision melody pipeline (declared melody) ──────────────────────
        // 1) OCTAVE-FOLD + continuity: 3-state DP over {f/2, f, 2f} picks the
        //    octave nearest the running reference (greedy Viterbi). Kills the
        //    classic octave errors.
        // 2) 5-tap median filter on the folded track (single-frame spikes).
        // 3) Segmentation: same note while within 90 cents; 3 dead frames end it.
        // 4) Merge same-pitch notes across <70ms breath gaps.
        std::vector<float> track(numFrames, 0.0f);
        std::vector<float> trackConf(numFrames, 0.0f);

        std::vector<float> voiced;
        voiced.reserve(static_cast<size_t>(numFrames));
        for (int f = 0; f < numFrames; ++f) {
            if (framePitch[f] > 55.0f && framePitch[f] < 1600.0f && frameConf[f] > 0.4f && frameRms[f] > rmsFloor) {
                voiced.push_back(framePitch[f]);
            }
        }
        float reference = 0.0f;
        if (!voiced.empty()) {
            std::sort(voiced.begin(), voiced.end());
            reference = voiced[voiced.size() / 2]; // median → robust to octave jumps
        }

        for (int f = 0; f < numFrames; ++f) {
            float const hz0 = framePitch[f];
            if (!(hz0 > 55.0f && hz0 < 1600.0f && frameConf[f] > 0.35f && frameRms[f] > rmsFloor)) continue;
            float const candidates[3] = { hz0 * 0.5f, hz0, hz0 * 2.0f };
            float const ref = reference > 0.0f ? reference : hz0;
            float best = hz0;
            float bestCents = 1e9f;
            for (float c : candidates) {
                if (c < 55.0f || c > 1600.0f) continue;
                float const cents = std::abs(120.0f * std::log2(c / ref));
                if (cents < bestCents) {
                    bestCents = cents;
                    best = c;
                }
            }
            track[f] = best;
            trackConf[f] = frameConf[f];
            reference = 0.85f * reference + 0.15f * best;
        }

        std::vector<float> smoothed = track;
        for (int f = 0; f < numFrames; ++f) {
            if (track[f] <= 0.0f) continue;
            float window[5];
            int count = 0;
            for (int k = -2; k <= 2; ++k) {
                int const idx = f + k;
                if (idx >= 0 && idx < numFrames && track[idx] > 0.0f) window[count++] = track[idx];
            }
            for (int a = 1; a < count; ++a) {
                for (int b = a; b > 0 && window[b] < window[b - 1]; --b) std::swap(window[b], window[b - 1]);
            }
            smoothed[f] = window[count / 2];
        }

        // Onset flags (attack frames) for onset-gated splitting.
        std::vector<char> onsetFlag(numFrames, 0);
        for (auto const& h : hits) {
            int const hf = static_cast<int>(std::round(h.timeSec * sampleRate / HOP));
            for (int d = -1; d <= 1; ++d) {
                int const idx = hf + d;
                if (idx >= 0 && idx < numFrames) onsetFlag[idx] = 1;
            }
        }

        int segStart = -1;
        int unvoicedRun = 0;
        float segAnchor = 0.0f;   // pitch at note onset: FIXED stability reference
        float segPitch = 0.0f;    // running estimate (for reporting)
        float segConfSum = 0.0f;
        int segFrames = 0;
        float segPeakRms = 0.0f;
        int overRun = 0;          // consecutive frames past the sustained-move gate
        bool segFromOnset = false;

        auto flushNote = [&](int endFrame) {
            if (segStart < 0) return;
            double const dur = (endFrame - segStart) * static_cast<double>(HOP) / sampleRate;
            if (dur >= 0.045 && segFrames > 0) {
                MelodicNote n;
                n.freqHz = segPitch;
                n.midiNote = juce::jlimit(24, 96, static_cast<int>(std::round(69.0 + 12.0 * std::log2(segPitch / 440.0))));
                n.startSec = segStart * static_cast<double>(HOP) / sampleRate;
                n.durationSec = dur;
                n.velocity = juce::jlimit(0.2f, 1.0f, (segPeakRms / std::max(0.01f, globalPeak)) * 1.2f);
                n.conf = segConfSum / static_cast<float>(segFrames);
                n.onsetAttack = segFromOnset;
                notes.push_back(n);
            }
            segStart = -1;
            segFrames = 0;
            segConfSum = 0.0f;
            segPeakRms = 0.0f;
            overRun = 0;
            segFromOnset = false;
        };

        auto startNote = [&](int f, float hz, bool fromOnset) {
            segStart = f;
            segAnchor = hz;
            segPitch = hz;
            segConfSum = trackConf[f];
            segFrames = 1;
            segPeakRms = frameRms[f];
            overRun = 0;
            segFromOnset = fromOnset;
        };

        for (int f = 0; f < numFrames; ++f) {
            float const hz = smoothed[f];
            bool const voicedFrame = hz > 0.0f && trackConf[f] > 0.35f;
            if (!voicedFrame) {
                if (segStart >= 0 && ++unvoicedRun >= 3) flushNote(f - unvoicedRun + 1);
                continue;
            }
            unvoicedRun = 0;
            if (segStart < 0) { startNote(f, hz, onsetFlag[f] != 0); continue; }

            // Compare against the note's START pitch (fixed anchor). The old EMA
            // reference drifted with the voice, so glides never split a phrase.
            float const centsAnchor = std::abs(120.0f * std::log2(hz / segAnchor));
            bool const onsetHere = onsetFlag[f] != 0;
            int const ageFrames = f - segStart;

            // Split rules:
            //  a) clear leap (>= 180 cents) — immediate;
            //  b) sustained move (>= 100 cents held 3 frames, ~35ms);
            //  c) fresh onset after the first frames (re-articulation / new syllable).
            bool const leap = centsAnchor >= 180.0f;
            bool const onsetSplit = onsetHere && ageFrames >= 2;
            overRun = (centsAnchor >= 100.0f) ? overRun + 1 : 0;
            bool const sustainedMove = overRun >= 3;

            if (leap || sustainedMove || onsetSplit) {
                flushNote(f);
                startNote(f, hz, onsetHere);
            } else {
                segPitch = 0.85f * segPitch + 0.15f * hz;
                segConfSum += trackConf[f];
                segFrames++;
                segPeakRms = std::max(segPeakRms, frameRms[f]);
            }
        }
        flushNote(numFrames);

        // Merge same-midi neighbors across a short breath gap — but never merge
        // a re-articulated note (onset attack): that separation IS the rhythm.
        // EXCEPTION (jitter-split merge, 2026-10-06): when BOTH segments are
        // micro-short (<200ms) with a near-touching gap (<60ms) and the pitch
        // is within 30 cents, the split is tracker jitter (an onset-attacked
        // micro pair inside one sung gesture) — merge it; keep real repeats.
        if (notes.size() >= 2) {
            std::vector<MelodicNote> merged;
            for (auto const& n : notes) {
                if (!merged.empty()) {
                    auto& prev = merged.back();
                    double const gap = n.startSec - (prev.startSec + prev.durationSec);
                    bool const closePitch = std::abs(120.0f * std::log2(n.freqHz / prev.freqHz)) < 30.0f;
                    bool const microPair = (n.durationSec < 0.20 && prev.durationSec < 0.20 && gap < 0.06);
                    if ((!n.onsetAttack || microPair) && (n.midiNote == prev.midiNote || closePitch) && gap < 0.07) {
                        prev.freqHz = static_cast<float>((prev.freqHz * prev.durationSec + n.freqHz * n.durationSec) / std::max(1e-6, prev.durationSec + n.durationSec));
                        prev.durationSec = prev.durationSec + n.durationSec + std::max(0.0, gap);
                        prev.conf = 0.5f * (prev.conf + n.conf);
                        continue;
                    }
                }
                merged.push_back(n);
            }
            notes = std::move(merged);
        }
    } else {
        // Legacy path (auto / beat): keep the original naive segmentation.
        int noteStartFrame = -1;
        float noteAccumPitch = 0.0f;
        int noteFrameCount = 0;
        float noteMaxRms = 0.0f;

        for (int f = 0; f < numFrames; ++f) {
            float const pitch = framePitch[f];
            bool const isVoiced = (pitch >= 50.0f && pitch <= 1400.0f && frameRms[f] > rmsFloor);

            if (isVoiced) {
                if (noteStartFrame < 0) {
                    noteStartFrame = f;
                    noteAccumPitch = pitch;
                    noteFrameCount = 1;
                    noteMaxRms = frameRms[f];
                } else {
                    float const avgPitch = noteAccumPitch / noteFrameCount;
                    float const semitoneDiff = std::abs(12.0f * std::log2(pitch / avgPitch));
                    if (semitoneDiff < 1.5f) {
                        noteAccumPitch += pitch;
                        noteFrameCount++;
                        if (frameRms[f] > noteMaxRms) noteMaxRms = frameRms[f];
                    } else {
                        if (noteFrameCount >= 3) {
                            float const finalHz = noteAccumPitch / noteFrameCount;
                            int const midi = juce::jlimit(24, 96, static_cast<int>(std::round(69.0 + 12.0 * std::log2(finalHz / 440.0))));
                            notes.push_back({ midi, finalHz, (noteStartFrame * HOP) / sampleRate, (noteFrameCount * HOP) / sampleRate, juce::jlimit(0.2f, 1.0f, (noteMaxRms / std::max(0.01f, globalPeak)) * 1.2f) });
                        }
                        noteStartFrame = f;
                        noteAccumPitch = pitch;
                        noteFrameCount = 1;
                        noteMaxRms = frameRms[f];
                    }
                }
            } else {
                if (noteStartFrame >= 0) {
                    if (noteFrameCount >= 3) {
                        float const finalHz = noteAccumPitch / noteFrameCount;
                        int const midi = juce::jlimit(24, 96, static_cast<int>(std::round(69.0 + 12.0 * std::log2(finalHz / 440.0))));
                        notes.push_back({ midi, finalHz, (noteStartFrame * HOP) / sampleRate, (noteFrameCount * HOP) / sampleRate, juce::jlimit(0.2f, 1.0f, (noteMaxRms / std::max(0.01f, globalPeak)) * 1.2f) });
                    }
                    noteStartFrame = -1;
                }
            }
        }
        if (noteStartFrame >= 0 && noteFrameCount >= 3) {
            float const finalHz = noteAccumPitch / noteFrameCount;
            int const midi = juce::jlimit(24, 96, static_cast<int>(std::round(69.0 + 12.0 * std::log2(finalHz / 440.0))));
            notes.push_back({ midi, finalHz, (noteStartFrame * HOP) / sampleRate, (noteFrameCount * HOP) / sampleRate, juce::jlimit(0.2f, 1.0f, (noteMaxRms / std::max(0.01f, globalPeak)) * 1.2f) });
        }
    }

    juce::String mode = "beatbox";
    if (notes.size() >= 2) {
        double totalNoteDuration = 0.0;
        for (auto const& n : notes) totalNoteDuration += n.durationSec;
        if (totalNoteDuration > 0.35)
            mode = "melody";
    }

    int estimatedBpm = 120;
    if (hits.size() >= 3) {
        std::vector<double> intervals;
        for (size_t i = 1; i < hits.size(); ++i) {
            double const dt = hits[i].timeSec - hits[i-1].timeSec;
            if (dt > 0.1 && dt < 1.5)
                intervals.push_back(dt);
        }
        if (!intervals.empty()) {
            double avgDt = 0.0;
            for (auto dt : intervals) avgDt += dt;
            avgDt /= static_cast<double>(intervals.size());
            double bpm = 60.0 / avgDt;
            while (bpm < 75.0) bpm *= 2.0;
            while (bpm > 165.0) bpm /= 2.0;
            estimatedBpm = juce::jlimit(60, 200, static_cast<int>(std::round(bpm)));
        }
    }

    // Declared intent beats inference: if the artist chose Melody or Beat before
    // recording, that mode is truth — no guessing (an FX take never dresses as
    // "6 hats" again). Auto mode (0) keeps the heuristic for legacy paths.
    if (forcedMode == 1) mode = "melody";
    else if (forcedMode == 2) mode = "beatbox";

    auto* root = new juce::DynamicObject();
    root->setProperty("mode", mode);
    root->setProperty("bpm", estimatedBpm);
    root->setProperty("durationSec", static_cast<float>(totalSamples / sampleRate));
    root->setProperty("peak", globalPeak);
    root->setProperty("rms", globalRms);

    juce::Array<juce::var> hitsArray;
    for (auto const& h : hits) {
        auto* hitObj = new juce::DynamicObject();
        hitObj->setProperty("type", h.type);
        hitObj->setProperty("time", static_cast<float>(h.timeSec));
        hitObj->setProperty("vel", h.velocity);
        hitObj->setProperty("centroid", h.centroid);
        hitsArray.add(juce::var(hitObj));
    }
    root->setProperty("hits", hitsArray);

    // ── Spectral octave referee ──────────────────────────────────────────
    // The YIN+fold pipeline can land a whole note an octave HIGH when the
    // fundamental is weak (quiet hums): sub-octave energy at f/2 is the
    // giveaway — natural voices do not energize below their fundamental.
    // For each note, compare windowed DFT magnitude at f/2 vs f across its
    // frames; ratio > 0.5 → halve (loop twice to catch double-octave slips).
    // FFT referee validated 2026-10-06: held D3 147Hz (480k) vs D4 294Hz
    // (137k) while the fold claimed D4.
    {
        auto toneMag = [&](float const* frame, float freq) {
            double re = 0.0, im = 0.0;
            for (int i = 0; i < N; ++i) {
                double const w = 0.5 - 0.5 * std::cos(2.0 * juce::MathConstants<double>::pi * i / (N - 1));
                double const ph = 2.0 * juce::MathConstants<double>::pi * freq * i / sampleRate;
                re += frame[i] * w * std::cos(ph);
                im += frame[i] * w * std::sin(ph);
            }
            return std::sqrt(re * re + im * im);
        };

        for (auto& n : notes) {
            for (int pass = 0; pass < 2; ++pass) {
                int const f0 = juce::jlimit(0, numFrames - 1, static_cast<int>(n.startSec * sampleRate / HOP));
                int const f1 = juce::jlimit(f0 + 1, numFrames, static_cast<int>((n.startSec + n.durationSec) * sampleRate / HOP));
                double sumFull = 0.0, sumHalf = 0.0;
                int cnt = 0;
                for (int f = f0; f < f1; ++f) {
                    float const* fp = buffer + f * HOP;
                    sumFull += toneMag(fp, n.freqHz);
                    sumHalf += toneMag(fp, n.freqHz * 0.5f);
                    ++cnt;
                }
                if (cnt <= 0) break;
                double const ratio = sumHalf / std::max(1.0, sumFull);
                if (ratio > 0.5 && n.freqHz * 0.5f >= 40.0f) {
                    n.freqHz *= 0.5f;
                    n.midiNote = juce::jlimit(24, 96, static_cast<int>(std::round(69.0 + 12.0 * std::log2(n.freqHz / 440.0))));
                } else {
                    break;
                }
            }
        }
    }

    juce::Array<juce::var> notesArray;
    for (auto const& n : notes) {
        auto* noteObj = new juce::DynamicObject();
        noteObj->setProperty("midi", n.midiNote);
        noteObj->setProperty("freq", n.freqHz);
        noteObj->setProperty("start", static_cast<float>(n.startSec));
        noteObj->setProperty("duration", static_cast<float>(n.durationSec));
        noteObj->setProperty("vel", n.velocity);
        noteObj->setProperty("conf", n.conf);
        // 12-TET snap companion: raw freqHz stays untouched as the honest
        // measurement; freqSnap is the in-tune playback pitch (midiNote is
        // already the rounded semitone); centsOff shows the performance drift.
        {
            float const snapHz = 440.0f * std::pow(2.0f, static_cast<float>(n.midiNote - 69) / 12.0f);
            noteObj->setProperty("freqSnap", snapHz);
            noteObj->setProperty("centsOff", 1200.0f * std::log2(n.freqHz / snapHz));
        }
        notesArray.add(juce::var(noteObj));
    }
    root->setProperty("notes", notesArray);

    juce::String const jsonStr = juce::JSON::toString(juce::var(root));

    // P11: no file write here: the TS persists voice-take.json from the /pd/voice/event reply sent below.

    // Phase 3 (slice): persist the take as a real WAV and register it as a
    // first-class moodboard artifact, so any agent can audition/analyse/route it.
    juce::String wavPath;
    {
        auto const takeDir = ProjectInfo::appDataDir.getChildFile("recordings");
        takeDir.createDirectory();
        auto const takeFile = takeDir.getChildFile("take_" + juce::String(juce::Time::getCurrentTime().toMilliseconds()) + ".wav");
        juce::WavAudioFormat wavFormat;
        std::unique_ptr<juce::FileOutputStream> stream(takeFile.createOutputStream());
        if (stream) {
            std::unique_ptr<juce::AudioFormatWriter> writer(wavFormat.createWriterFor(stream.get(), sampleRate, 1, 16, {}, 0));
            if (writer) {
                stream.release(); // writer owns the stream on success
                juce::AudioBuffer<float> takeBuffer(1, totalSamples);
                takeBuffer.copyFrom(0, 0, buffer, totalSamples);
                if (writer->writeFromAudioSampleBuffer(takeBuffer, 0, totalSamples)) {
                    wavPath = takeFile.getFullPathName();
                }
            }
        }
    }
    if (processor) {
        McpSession::McpVoiceTake take;
        take.id = wavPath.isNotEmpty() ? juce::File(wavPath).getFileNameWithoutExtension()
                                       : "take_" + juce::String(juce::Time::getCurrentTime().toMilliseconds());
        take.wavPath = wavPath;
        take.json = jsonStr;
        take.mode = mode.toLowerCase();
        take.bpm = estimatedBpm;
        take.hitCount = static_cast<int>(hits.size());
        take.noteCount = static_cast<int>(notes.size());
        take.durationSec = static_cast<double>(totalSamples) / sampleRate;

        // 64-bucket peak envelope for the on-canvas chip waveform.
        {
            constexpr int numBuckets = 64;
            take.peaks.assign(numBuckets, 0.0f);
            int const per = juce::jmax(1, totalSamples / numBuckets);
            for (int bk = 0; bk < numBuckets; ++bk) {
                int const start = bk * per;
                int const end = juce::jmin(totalSamples, start + per);
                float peak = 0.0f;
                for (int i = start; i < end; ++i) {
                    peak = juce::jmax(peak, std::abs(buffer[i]));
                }
                take.peaks[bk] = peak;
            }
        }

        processor->getMcp()->session.addMcpVoiceTake(std::move(take));
    }

    sendReply("/pd/voice/event", jsonStr);
    sendConsoleLog("MCP: Voice take analyzed -> mode: " + mode + " (" + juce::String(hits.size()) + " hits, " + juce::String(notes.size()) + " notes, " + juce::String(estimatedBpm) + " BPM)", false);

    // STAGING LAW: the take parks (WAV on disk + Staging Bay row + moodboard rail).
    // Nothing is sent to the AI here — recording must never auto-build a patch.
    // The artist commits explicitly (Enter / ⚡), and the rail carries the take.
}

extern "C" int ugen_getsortno(void); // d_ugen.c: number of DSP sortings so far (P3.4 S5)

ProbeManager::ProbeManager(MCPBridge* owner)
    : bridge(owner)
{
}

void ProbeManager::audioTick()
{
    bool any = false;
    for (auto& probe : probes)
        any = any || probe.active.load(std::memory_order_relaxed);
    if (!any || !bridge || !bridge->processor)
        return;
    // P3.4 S5: read the probed connections only under the Pd lock (nothing frees them meanwhile) and only
    // while the DSP sort number still equals the one they were resolved at (a rebuild may have freed them).
    // A busy lock skips this block's reading; it never makes the audio thread wait.
    juce::ScopedTryLock const pdLock(bridge->processor->audioLock);
    if (!pdLock.isLocked() || pd_getdspstate() == 0)
        return;
    int const sortNo = ugen_getsortno();

    for (auto& probe : probes) {
        if (!probe.active.load(std::memory_order_acquire)) continue; // pairs with startProbe's release (P3.4 S11, TSan)
        if (probe.epoch.load(std::memory_order_acquire) != sortNo) {
            probe.needsResolve.store(true, std::memory_order_release);
            continue;
        }

        auto* oc = probe.outconnect.load(std::memory_order_acquire);
        if (!oc) continue;

        auto* signal = outconnect_get_signal(oc);
        if (!signal || !signal->s_vec) continue;

        int n = signal->s_n;
        if (n <= 0) continue;
        float const* vec = signal->s_vec; // read only: the probe never changes the signal

        // V1 AC taps: a new use of this slot starts a fresh blocker (and empty window sums), on this thread.
        if (uint32_t const acEpoch = probe.acEpoch.load(std::memory_order_acquire); acEpoch != probe.acEpochSeen) {
            probe.acEpochSeen = acEpoch;
            probe.acBlocker.reset(probe.acCoeff.load(std::memory_order_relaxed));
            probe.windowAcSumSq.store(0.0, std::memory_order_relaxed);
            probe.windowSum.store(0.0, std::memory_order_relaxed);
            probe.windowAcPeak.store(0.0f, std::memory_order_relaxed);
            probe.windowAcCount.store(0, std::memory_order_relaxed);
            probe.windowSwings.store(0, std::memory_order_relaxed);
            probe.windowRawMin.store(0.0f, std::memory_order_relaxed);
            probe.windowRawMax.store(0.0f, std::memory_order_relaxed);
        }
        mcp::ac::AcStats blockAc;
        mcp::ac::accumulate(probe.acBlocker, blockAc, vec, n);

        if (probe.windowMode.load(std::memory_order_relaxed)) {
            // T2b: an armed-trace tap keeps the largest block peak since it started; no queue, no ring.
            float blockPeak = 0.0f;
            for (int i = 0; i < n; i++)
                blockPeak = std::max(blockPeak, std::abs(vec[i]));
            if (blockPeak > probe.windowPeak.load(std::memory_order_relaxed))
                probe.windowPeak.store(blockPeak, std::memory_order_relaxed);
            probe.windowAcSumSq.store(probe.windowAcSumSq.load(std::memory_order_relaxed) + blockAc.acSumSq, std::memory_order_relaxed);
            probe.windowSum.store(probe.windowSum.load(std::memory_order_relaxed) + blockAc.sum, std::memory_order_relaxed);
            if (blockAc.acPeak > probe.windowAcPeak.load(std::memory_order_relaxed))
                probe.windowAcPeak.store(blockAc.acPeak, std::memory_order_relaxed);
            if (blockAc.count > 0) { // slice 3: the window's raw range (the first counted block sets it)
                bool const first = probe.windowAcCount.load(std::memory_order_relaxed) == 0;
                probe.windowRawMin.store(first ? blockAc.rawMin : std::min(probe.windowRawMin.load(std::memory_order_relaxed), blockAc.rawMin), std::memory_order_relaxed);
                probe.windowRawMax.store(first ? blockAc.rawMax : std::max(probe.windowRawMax.load(std::memory_order_relaxed), blockAc.rawMax), std::memory_order_relaxed);
            }
            probe.windowAcCount.store(probe.windowAcCount.load(std::memory_order_relaxed) + blockAc.count, std::memory_order_relaxed);
            probe.windowSwings.store(probe.windowSwings.load(std::memory_order_relaxed) + blockAc.swings, std::memory_order_relaxed);
            probe.windowBlocks.store(probe.windowBlocks.load(std::memory_order_relaxed) + 1, std::memory_order_release);
            continue;
        }

        float sumSq = 0.0f, peak = 0.0f;
        for (int i = 0; i < n; i++) {
            float s = vec[i];
            float abs_s = std::abs(s);
            sumSq += s * s;
            if (abs_s > peak) peak = abs_s;
        }
        float rms = std::sqrt(sumSq / static_cast<float>(n));

        ProbeResult result { probe.probeId, rms, peak, n, blockAc.acSumSq, blockAc.sum, blockAc.acPeak, static_cast<int>(blockAc.count), static_cast<int>(blockAc.swings) };
        probe.resultQueue.try_enqueue(result);

        int writePos = probe.ringWritePos.load(std::memory_order_relaxed);
        for (int i = 0; i < n; i++) {
            probe.ringBuffer[(writePos + i) % PROBE_RING_SIZE].store(vec[i], std::memory_order_relaxed);
        }
        probe.ringWritePos.store((writePos + n) % PROBE_RING_SIZE, std::memory_order_release);
    }
}

bool ProbeManager::finishWindowTap(uint32_t probeId, float& peakOut, int& blocksOut)
{
    WindowTapReading reading;
    bool const got = finishWindowTap(probeId, reading);
    if (got) {
        peakOut = reading.peak;
        blocksOut = reading.blocks;
    }
    return got;
}

bool ProbeManager::finishWindowTap(uint32_t probeId, WindowTapReading& out)
{
    for (auto& probe : probes) {
        if (probe.probeId != probeId || !probe.windowMode.load(std::memory_order_acquire)) continue;
        // The tap may have ended by itself (grace period); its peak stays in the slot until the slot is reused.
        probe.active.store(false, std::memory_order_release);
        probe.outconnect.store(nullptr, std::memory_order_release);
        probe.windowMode.store(false, std::memory_order_release);
        out.blocks = probe.windowBlocks.load(std::memory_order_acquire); // pairs with the tick's release: the sums below are its
        out.peak = probe.windowPeak.load(std::memory_order_relaxed);
        out.ac.acSumSq = probe.windowAcSumSq.load(std::memory_order_relaxed);
        out.ac.sum = probe.windowSum.load(std::memory_order_relaxed);
        out.ac.acPeak = probe.windowAcPeak.load(std::memory_order_relaxed);
        out.ac.count = probe.windowAcCount.load(std::memory_order_relaxed);
        out.ac.swings = probe.windowSwings.load(std::memory_order_relaxed);
        out.ac.rawMin = probe.windowRawMin.load(std::memory_order_relaxed); // slice 3 (valid when count > 0)
        out.ac.rawMax = probe.windowRawMax.load(std::memory_order_relaxed);
        return true;
    }
    return false;
}

int ProbeManager::startProbe(t_outconnect* oc, int const epoch, const juce::String& canvasName, const juce::String& tempId, int outletIndex, const juce::String& correlationId, int durationMs, bool windowMode)
{
    for (auto& probe : probes) {
        // A window tap that has ended but was not read keeps its slot's numbers until the slot is needed.
        if (!probe.active.load(std::memory_order_acquire)) {
            ProbeResult discard;
            while (probe.resultQueue.try_dequeue(discard)) {}
            probe.windowPeak.store(0.0f, std::memory_order_relaxed);
            probe.windowBlocks.store(0, std::memory_order_relaxed);
            // V1 AC taps: empty for a read before the first block; the tick resets them again at the new epoch.
            probe.windowAcSumSq.store(0.0, std::memory_order_relaxed);
            probe.windowSum.store(0.0, std::memory_order_relaxed);
            probe.windowAcPeak.store(0.0f, std::memory_order_relaxed);
            probe.windowAcCount.store(0, std::memory_order_relaxed);
            probe.windowSwings.store(0, std::memory_order_relaxed);
            probe.windowRawMin.store(0.0f, std::memory_order_relaxed);
            probe.windowRawMax.store(0.0f, std::memory_order_relaxed);
            probe.acCoeff.store(mcp::ac::coefficientFor(bridge && bridge->processor ? bridge->processor->getSampleRate() : 0.0), std::memory_order_relaxed);
            probe.acEpoch.fetch_add(1, std::memory_order_release);
            probe.spectral = false;
            probe.windowMode.store(windowMode, std::memory_order_release);

            probe.probeId = nextProbeId.fetch_add(1);
            if (probe.probeId == 0) probe.probeId = nextProbeId.fetch_add(1);
            probe.correlationId = correlationId;
            probe.canvasName = canvasName;
            probe.tempId = tempId;
            probe.outletIndex = outletIndex;
            probe.durationMs = std::max(20, durationMs);
            probe.startTimeMs = juce::Time::getMillisecondCounter();
            probe.accRms = 0.0f;
            probe.accPeak = 0.0f;
            probe.accBlocks = 0;
            probe.accAc = {};
            probe.ringWritePos.store(0, std::memory_order_relaxed);
            for (auto& s : probe.ringBuffer) s.store(0.0f, std::memory_order_relaxed);
            probe.needsResolve.store(false, std::memory_order_relaxed);
            probe.epoch.store(epoch, std::memory_order_release);
            probe.outconnect.store(oc, std::memory_order_release);
            probe.active.store(true, std::memory_order_release);
            return static_cast<int>(probe.probeId);
        }
    }
    return -1;
}

void ProbeManager::stopProbe(uint32_t probeId, const juce::String& correlationId)
{
    for (auto& probe : probes) {
        if (probe.active.load(std::memory_order_acquire) && probe.probeId == probeId) {
            ProbeResult item;
            while (probe.resultQueue.try_dequeue(item)) {
                probe.accRms += item.rms * item.rms;
                if (item.peak > probe.accPeak) probe.accPeak = item.peak;
                probe.accBlocks++;
                probe.accAc.add({ item.acSumSq, item.sum, item.acPeak, static_cast<uint64_t>(std::max(0, item.acCount)), static_cast<uint64_t>(std::max(0, item.swings)) });
            }

            float meanRms = (probe.accBlocks > 0) ? std::sqrt(probe.accRms / static_cast<float>(probe.accBlocks)) : 0.0f;
            float peakVal = probe.accPeak;
            float rmsDb = (meanRms > 1e-7f) ? (20.0f * std::log10(meanRms)) : -100.0f;
            float peakDb = (peakVal > 1e-7f) ? (20.0f * std::log10(peakVal)) : -100.0f;

            float sampleRate = 44100.0f;
            if (bridge && bridge->processor) {
                sampleRate = static_cast<float>(bridge->processor->getSampleRate());
            }
            std::array<float, PROBE_RING_SIZE> ring;
            for (int i = 0; i < PROBE_RING_SIZE; i++) ring[i] = probe.ringBuffer[i].load(std::memory_order_relaxed);
            float freq = estimateFrequency(ring.data(), PROBE_RING_SIZE, sampleRate);

            auto corr = correlationId.isNotEmpty() ? correlationId : probe.correlationId;
            if (corr.isNotEmpty() && bridge) {
                juce::OSCMessage rep { juce::OSCAddressPattern("/meter/result/" + corr) };
                rep.addArgument(rmsDb);
                rep.addArgument(peakDb);
                rep.addArgument(freq);
                rep.addArgument(static_cast<int32>(probe.accBlocks));
                addAcArgs(rep, mcp::ac::levelsOf(probe.accAc)); // V1 args 4-7
                rep.addArgument(soundJson(peakDb, mcp::ac::levelsOf(probe.accAc), sampleRate)); // slice 2 (meter_verdict) arg 8
                bridge->sender.send(rep);
            }

            probe.active.store(false, std::memory_order_release);
            probe.outconnect.store(nullptr, std::memory_order_release);
            return;
        }
    }
}

void ProbeManager::stopAllProbes(const juce::String& correlationId)
{
    for (auto& probe : probes) {
        if (probe.active.load(std::memory_order_acquire)) {
            probe.active.store(false, std::memory_order_release);
            probe.outconnect.store(nullptr, std::memory_order_release);
            if (probe.correlationId.isNotEmpty() && bridge) {
                bridge->sendReply("/meter/error/" + probe.correlationId, "Probe cancelled");
            }
        }
    }
    if (correlationId.isNotEmpty() && bridge) {
        bridge->sendRawReply("/meter/stop_all/reply/" + correlationId);
    }
}

void ProbeManager::collectResults()
{
    auto now = juce::Time::getMillisecondCounter();
    float sampleRate = 44100.0f;
    if (bridge && bridge->processor) {
        sampleRate = static_cast<float>(bridge->processor->getSampleRate());
    }

    for (auto& probe : probes) {
        if (!probe.active.load(std::memory_order_acquire)) continue; // pairs with startProbe's release (P3.4 S11, TSan)

        // P3.4 S5: the DSP chain was rebuilt since the probe was resolved: resolve it again under the Pd lock,
        // or end it with an error when its source is gone (it used to read freed memory).
        if (probe.needsResolve.load(std::memory_order_acquire) && bridge) {
            juce::String err;
            sys_lock();
            t_outconnect* oc = bridge->resolveProbeTarget(probe.canvasName, probe.tempId, probe.outletIndex, err);
            int const sortNo = ugen_getsortno();
            if (oc) {
                probe.outconnect.store(oc, std::memory_order_release);
                probe.epoch.store(sortNo, std::memory_order_release);
                probe.needsResolve.store(false, std::memory_order_release);
            } else {
                probe.active.store(false, std::memory_order_release);
                probe.outconnect.store(nullptr, std::memory_order_release);
            }
            sys_unlock();
            if (!oc) {
                // T2b: a window tap has no request to answer; the trace read reports the outlet as unread.
                if (!probe.windowMode.load(std::memory_order_acquire))
                    bridge->sendReply((probe.spectral ? "/meter/spectral/error/" : "/meter/error/") + probe.correlationId,
                                      "probe target deleted: " + (err.isNotEmpty() ? err : probe.tempId));
                probe.spectral = false;
                continue;
            }
        }

        if (probe.windowMode.load(std::memory_order_acquire)) {
            // T2b: nobody read this window tap in time: end it quietly (its slot is free again); a late read
            // still finds the peak until the slot is reused.
            if (now - probe.startTimeMs >= static_cast<juce::int64>(probe.durationMs)) {
                probe.active.store(false, std::memory_order_release);
                probe.outconnect.store(nullptr, std::memory_order_release);
            }
            continue;
        }

        ProbeResult item;
        while (probe.resultQueue.try_dequeue(item)) {
            probe.accRms += item.rms * item.rms;
            if (item.peak > probe.accPeak) probe.accPeak = item.peak;
            probe.accBlocks++;
            probe.accAc.add({ item.acSumSq, item.sum, item.acPeak, static_cast<uint64_t>(std::max(0, item.acCount)), static_cast<uint64_t>(std::max(0, item.swings)) });
        }

        if (now - probe.startTimeMs >= static_cast<juce::int64>(probe.durationMs)) {
            if (probe.accBlocks == 0) {
                juce::String errCorr = probe.correlationId;
                bool wasSpectral = probe.spectral;
                probe.spectral = false;
                probe.active.store(false, std::memory_order_release);
                probe.outconnect.store(nullptr, std::memory_order_release);
                if (bridge) {
                    juce::String errAddr = wasSpectral ? "/meter/spectral/error/" : "/meter/error/";
                    bridge->sendReply(errAddr + errCorr, "Timeout: No audio blocks processed (is DSP running?)");
                }
                continue;
            }

            float meanRms = std::sqrt(probe.accRms / static_cast<float>(probe.accBlocks));
            float peakVal = probe.accPeak;
            float rmsDb = (meanRms > 1e-7f) ? (20.0f * std::log10(meanRms)) : -100.0f;
            float peakDb = (peakVal > 1e-7f) ? (20.0f * std::log10(peakVal)) : -100.0f;
            std::array<float, PROBE_RING_SIZE> linearBuf;
            int wPos = probe.ringWritePos.load(std::memory_order_acquire);
            for (int i = 0; i < PROBE_RING_SIZE; i++) {
                linearBuf[i] = probe.ringBuffer[(wPos + i) % PROBE_RING_SIZE].load(std::memory_order_relaxed);
            }
            float freq = estimateFrequency(linearBuf.data(), PROBE_RING_SIZE, sampleRate);

            if (probe.spectral && bridge) {
                // ONE FFT implementation: delegate to the shared helper (#78),
                // then overlay the probe's own windowed loudness/pitch + metadata
                // so the spectral result stays consistent with the non-spectral
                // /meter/result path (same rmsDb/peakDb/fundamental).
                juce::var specVar = spectralVarFromSamples(linearBuf.data(), PROBE_RING_SIZE, sampleRate);
                if (auto* rootObj = specVar.getDynamicObject()) {
                    rootObj->setProperty("rmsDb", rmsDb);
                    rootObj->setProperty("peakDb", peakDb);
                    rootObj->setProperty("fundamental", freq);
                    rootObj->setProperty("sampleRate", sampleRate);
                    rootObj->setProperty("blocks", static_cast<int>(probe.accBlocks));
                    auto const ac = mcp::ac::levelsOf(probe.accAc); // V1 AC taps
                    rootObj->setProperty("acRmsDb", ac.acRmsDb);
                    rootObj->setProperty("acPeakDb", ac.acPeakDb);
                    rootObj->setProperty("dcDb", ac.dcDb);
                    rootObj->setProperty("tone", ac.tone);
                    rootObj->setProperty("sound", juce::JSON::parse(soundJson(peakDb, ac, sampleRate))); // slice 2 (meter_verdict)

                    juce::String jsonString = juce::JSON::toString(specVar, true);
                    juce::OSCMessage rep { juce::OSCAddressPattern("/meter/spectral/result/" + probe.correlationId) };
                    rep.addArgument(jsonString);
                    bridge->sender.send(rep);
                } else {
                    bridge->sendReply("/meter/spectral/error/" + probe.correlationId, "spectral analysis failed");
                }
                probe.spectral = false;

            } else if (bridge) {
                juce::OSCMessage rep { juce::OSCAddressPattern("/meter/result/" + probe.correlationId) };
                rep.addArgument(rmsDb);
                rep.addArgument(peakDb);
                rep.addArgument(freq);
                rep.addArgument(static_cast<int32>(probe.accBlocks));
                addAcArgs(rep, mcp::ac::levelsOf(probe.accAc)); // V1 args 4-7
                rep.addArgument(soundJson(peakDb, mcp::ac::levelsOf(probe.accAc), sampleRate)); // slice 2 (meter_verdict) arg 8
                bridge->sender.send(rep);
            }

            probe.active.store(false, std::memory_order_release);
            probe.outconnect.store(nullptr, std::memory_order_release);
        }
    }
}

int ProbeManager::getActiveProbeCount() const
{
    int count = 0;
    for (auto const& probe : probes) {
        if (probe.active.load(std::memory_order_acquire)) {
            count++;
        }
    }
    return count;
}

bool MCPBridge::activateProbing()
{
    if (!plugdata_debugging_enabled()) {
        set_plugdata_debugging_enabled(1);
        sys_lock();
        canvas_update_dsp();
        sys_unlock();
        probeManager.setDebugEnabledByUs(true);
        return true;
    }
    return false;
}

t_outconnect* MCPBridge::resolveProbeTarget(const juce::String& canvasName, const juce::String& targetId, int outletIndex, juce::String& errorOut)
{
    if (!processor) {
        errorOut = "Processor unavailable";
        return nullptr;
    }

    t_canvas* cnv = processor->getMcp()->getCanvasBySymbol(canvasName);
    if (!cnv) {
        errorOut = "Canvas not found: " + canvasName;
        return nullptr;
    }

    // P5.1 sink floor: an MCP ref is a tempId or nothing (no gl_list index fallback).
    t_gobj* gobj = processor->getMcp()->resolveStableId(canvasName, targetId);

    if (!gobj) {
        errorOut = "Object not found: " + targetId;
        return nullptr;
    }

    t_object* obj = pd::Interface::checkObject(gobj);
    if (!obj) {
        errorOut = "Target is not a valid Pd object: " + targetId;
        return nullptr;
    }

    t_outlet* outlet = obj->ob_outlet;
    for (int i = 0; i < outletIndex && outlet; i++) {
        outlet = outlet->o_next;
    }
    if (!outlet) {
        errorOut = "Outlet " + juce::String(outletIndex) + " not found on object " + targetId;
        return nullptr;
    }

    if (outlet->o_sym != gensym("signal")) {
        errorOut = "Outlet " + juce::String(outletIndex) + " is not a signal outlet (control rate)";
        return nullptr;
    }

    if (!outlet->o_connections) {
        errorOut = "Signal outlet has no connections";
        return nullptr;
    }

    return outlet->o_connections;
}

void MCPBridge::timerCallback()
{
    // P3.4 S6: what the audio thread only flags (it used to callAsync these from the callback).
    if (voiceAnalyzePending.exchange(false, std::memory_order_acq_rel))
        analyzeCapturedVoice();
    if (midiCaptureAutoStopPending.exchange(false, std::memory_order_acq_rel))
        stopMidiCaptureAndStage();
    if (midiCapturing.load(std::memory_order_relaxed)) {
        juce::ScopedLock sl(midiCaptureLock);
        drainMidiCaptureRing(); // keeps the ring short during a long take
    }

    probeManager.collectResults();

    // Monitor tap (solo/mute): re-resolve the target each tick so a deleted or
    // rewired node can never leave a dangling s_vec on the audio thread; if the
    // node is gone, the tap turns itself off.
    if (processor && processor->getMcp()->session.mcpTapMode.load(std::memory_order_relaxed) != McpSession::mcpTapOff
        && mcpTapTempId.isNotEmpty()) {
        juce::String err;
        // P3.4 S5: under the Pd lock (this ran unlocked), with the DSP sort number of the same moment.
        sys_lock();
        t_outconnect* oc = resolveProbeTarget(mcpTapCanvas, mcpTapTempId, mcpTapOutlet, err);
        t_signal* sig = oc ? outconnect_get_signal(oc) : nullptr;
        bool const ok = sig && sig->s_vec;
        if (ok) {
            processor->getMcp()->session.mcpTapEpoch.store(ugen_getsortno(), std::memory_order_relaxed);
            processor->getMcp()->session.mcpTapSig.store(static_cast<void*>(sig), std::memory_order_release);
        }
        sys_unlock();
        if (!ok) {
            processor->getMcp()->session.mcpTapMode.store(McpSession::mcpTapOff, std::memory_order_relaxed);
            processor->getMcp()->session.mcpTapSig.store(nullptr, std::memory_order_relaxed);
            mcpTapTempId.clear();
        }
    }

    std::vector<MorphJob> activeJobs;
    std::vector<juce::String> completedIds;

    {
        const juce::ScopedLock sl(morphLock);
        for (auto& job : morphJobs) {
            job.currentStep++;
            float t = static_cast<float>(job.currentStep) / static_cast<float>(job.totalSteps);
            if (t > 1.0f) t = 1.0f;

            for (auto const& p : job.params) {
                float val = p.from + (p.to - p.from) * t;
                if (processor) {
                    processor->sendFloat(p.name.toRawUTF8(), val);
                }
            }

            if (job.currentStep >= job.totalSteps) {
                completedIds.push_back(job.correlationId);
            } else {
                activeJobs.push_back(job);
            }
        }
        morphJobs = activeJobs;
    }

    for (auto const& id : completedIds) {
        sendRawReply("/morph/run/done/" + id);
    }

    {
        const juce::ScopedLock sl(morphLock);
        // P3.4 S6: also keep ticking while a capture or the monitor tap needs it (the tap's re-resolve after
        // a DSP rebuild runs here too; /meter/tap never started the timer before).
        bool const tapOn = processor && processor->getMcp()->session.mcpTapMode.load(std::memory_order_relaxed) != McpSession::mcpTapOff;
        if (morphJobs.empty() && probeManager.getActiveProbeCount() == 0 && !tapOn
            && !midiCapturing.load(std::memory_order_relaxed) && !voiceCapturing.load(std::memory_order_relaxed)
            && !voiceAnalyzePending.load(std::memory_order_relaxed) && !midiCaptureAutoStopPending.load(std::memory_order_relaxed)) {
            stopTimer();
        }
    }
}

void MCPBridge::sendArtistNote(const juce::String& targetId, const juce::String& text)
{
    if (!canReply()) return;
    juce::OSCMessage msg { juce::OSCAddressPattern("/pd/ui/note") };
    msg.addArgument(targetId);
    msg.addArgument(text);
    sender.send(msg);
}

void MCPBridge::sendSelectionTelemetry(const juce::String& selector, const SmallArray<pd::Atom>& list)
{
    if (!canReply()) return;

    juce::String addr;
    if (selector.startsWith("/")) addr = selector;
    else if (selector == "selected_object") addr = "/pd/ui/selection";
    else if (selector == "selection_count") addr = "/pd/ui/count";
    else if (selector == "selection_indices") addr = "/pd/ui/indices";
    else addr = "/pd/ui/" + selector;

    juce::OSCMessage msg { juce::OSCAddressPattern(addr) };
    for (int i = 0; i < list.size(); ++i) {
        if (list[i].isFloat()) {
            msg.addArgument(list[i].getFloat());
        } else if (list[i].isSymbol()) {
            msg.addArgument(juce::String::fromUTF8(list[i].getSymbol()->s_name));
        }
    }
    sender.send(msg);
}

void MCPBridge::sendConsoleLog(const juce::String& message, bool isError, const juce::String& objectId)
{
    if (!canReply()) return;

    juce::OSCMessage msg { juce::OSCAddressPattern(isError ? "/pd/error" : "/pd/log") };
    msg.addArgument(message);
    if (objectId.isNotEmpty())
        msg.addArgument(objectId); // T2b: the culprit; the text stays argument 0, as before
    sender.send(msg);
}

void MCPBridge::setChatCallback(std::function<void(const juce::String& role, const juce::String& text)> cb)
{
    juce::ScopedLock sl(chatLock);
    chatCallback = std::move(cb);
}

void MCPBridge::addChatListener(void const* owner, std::function<void(const juce::String& role, const juce::String& text)> cb)
{
    if (owner == nullptr || !cb)
        return;
    addChatListener(owner, [cb = std::move(cb)](juce::String const& role, juce::String const& text, juce::String const&) { cb(role, text); });
}

void MCPBridge::addChatListener(void const* owner, std::function<void(const juce::String& role, const juce::String& text, const juce::String& mark)> cb)
{
    if (owner == nullptr || !cb)
        return;
    juce::ScopedLock sl(chatLock);
    for (auto& entry : chatListeners) {
        if (entry.first == owner) {
            entry.second = std::move(cb); // one listener per owner
            return;
        }
    }
    chatListeners.emplace_back(owner, std::move(cb));
}

void MCPBridge::removeChatListener(void const* owner)
{
    juce::ScopedLock sl(chatLock);
    std::erase_if(chatListeners, [owner](auto const& entry) { return entry.first == owner; });
}

void MCPBridge::setChatLineCallback(std::function<void(const juce::String& role, const juce::String& text, const juce::String& mark)> cb)
{
    juce::ScopedLock sl(chatLock);
    chatLineCallback = std::move(cb);
}

void MCPBridge::postChatMessage(const juce::String& role, const juce::String& text, const juce::String& mark)
{
    postMessage([this, role, text, mark]() {
        juce::ScopedLock sl(chatLock);
        // The sidebar first and unchanged; the other readers (the pill's answer line) after it.
        if (chatCallback) {
            chatCallback(role, text);
        }
        if (chatLineCallback) {
            chatLineCallback(role, text, mark);
        }
        for (size_t i = 0; i < chatListeners.size(); ++i)
            chatListeners[i].second(role, text, mark);
    });
}

void MCPBridge::sendPrompt(const juce::String& promptText)
{
    if (!canReply()) return;

    postChatMessage("user", promptText);

    juce::OSCMessage msg { juce::OSCAddressPattern("/pd/mcp_prompt") };
    msg.addArgument(promptText);
    sender.send(msg);
}

void MCPBridge::sendLaneChoice(bool deep)
{
    if (!canReply()) return;

    // The same wire as sendSelectionPrompt, minus the chat echo: no "You: deep" bubble, no thinking badge.
    juce::OSCMessage msg { juce::OSCAddressPattern("/pd/ui/prompt") };
    msg.addArgument(deep ? juce::String("deep") : juce::String("quick"));
    msg.addArgument(juce::String("spawn"));
    msg.addArgument(static_cast<int>(0)); // no selected object
    sender.send(msg);
}

void MCPBridge::sendLens(const juce::String& lens)
{
    if (!canReply()) return;
    juce::OSCMessage msg { juce::OSCAddressPattern("/pd/lens") };
    msg.addArgument(lens);
    sender.send(msg);
}

std::vector<mcp::toybox::Card> MCPBridge::getToyCards() const
{
    std::lock_guard<std::mutex> lock(toyLock);
    return toyCards;
}

void MCPBridge::setToyCards(std::string_view json)
{
    auto parsed = mcp::toybox::parseCards(json);
    if (parsed.ok) {
        {
            std::lock_guard<std::mutex> lock(toyLock);
            toyCards = std::move(parsed.cards);
        }
        toyRev.fetch_add(1, std::memory_order_acq_rel);
    }
    if (!parsed.problems.empty() && processor) {
        juce::StringArray lines;
        for (auto const& p : parsed.problems)
            lines.add(juce::String::fromUTF8(p.c_str()));
        auto const text = lines.joinIntoString("; ");
        postMessage([p = processor, text] { // the Pd console, as the drag pump's refusals (the message thread, under the Pd lock)
            McpHost::PdLockScope const lock(*p);
            post("%s", text.toRawUTF8());
        });
    }
}

void MCPBridge::sendSelectionPrompt(const juce::String& promptText, const juce::StringArray& targetTempIds, bool queue, const juce::String& chipsJson)
{
    if (!canReply()) return;

    postChatMessage("user", promptText);

    // /pd/ui/prompt <prompt> <mode> <count> <id...>
    // mode: "spawn" (default, Enter) = run the headless canvas agent now;
    //       "queue" (Shift+Enter) = leave it for the interactive chat to read.
    juce::OSCMessage msg { juce::OSCAddressPattern("/pd/ui/prompt") };
    msg.addArgument(promptText);
    msg.addArgument(queue ? juce::String("queue") : juce::String("spawn"));
    msg.addArgument(static_cast<int>(targetTempIds.size()));
    for (auto const& id : targetTempIds) {
        msg.addArgument(id);
    }
    if (chipsJson.isNotEmpty()) {
        msg.addArgument(juce::String("chips"));
        msg.addArgument(chipsJson);
    }
    sender.send(msg);
}

void MCPBridge::sendMidiTakePrompt(const juce::String& promptText, const juce::String& takeId, int noteCount, int bpm)
{
    if (!canReply()) return;

    postChatMessage("user", promptText);

    // /pd/ui/prompt <prompt> spawn 0 ai.midi <take id> <note count> <bpm>: no selected object (count 0), then the source of the take.
    juce::OSCMessage msg { juce::OSCAddressPattern("/pd/ui/prompt") };
    msg.addArgument(promptText);
    msg.addArgument(juce::String("spawn"));
    msg.addArgument(static_cast<int>(0));
    msg.addArgument(juce::String("ai.midi"));
    msg.addArgument(takeId);
    msg.addArgument(noteCount);
    msg.addArgument(bpm);
    sender.send(msg);
}

void MCPBridge::sendSketchStroke(const juce::String& subpatch, const juce::String& jsonPoints, bool isFastPath)
{
    if (!canReply()) return;
    juce::OSCMessage msg { juce::OSCAddressPattern("/pd/sketch/stroke") };
    msg.addArgument(subpatch);
    msg.addArgument(isFastPath ? 1 : 0);
    msg.addArgument(jsonPoints);
    sender.send(msg);
}

void MCPBridge::sendSketchBuild(const juce::String& subpatch, const juce::String& jsonStrokes, const juce::String& jsonBBox, const juce::String& prompt)
{
    if (!canReply()) return;
    juce::OSCMessage msg { juce::OSCAddressPattern("/pd/sketch/build") };
    msg.addArgument(subpatch);
    msg.addArgument(jsonStrokes);
    msg.addArgument(jsonBBox);
    msg.addArgument(prompt);
    sender.send(msg);
}

void MCPBridge::sendReferenceImage(const juce::String& path, float x, float y, float w, float h)
{
    if (!canReply()) return;
    juce::OSCMessage msg { juce::OSCAddressPattern("/pd/reference/image") };
    msg.addArgument(path);
    msg.addArgument(x);
    msg.addArgument(y);
    msg.addArgument(w);
    msg.addArgument(h);
    sender.send(msg);
}

// P4.2 S4: the one place a reply number gets its OSC type. A whole number goes out as int32 (a count, an index),
// anything else as float32. Values are unchanged; TypeScript reads both as Number.
static void addReplyNumber(juce::OSCMessage& msg, double value)
{
    constexpr double int32Limit = 2147483647.0;
    if (std::isfinite(value) && value == std::floor(value) && std::abs(value) <= int32Limit)
        msg.addInt32(static_cast<juce::int32>(value));
    else
        msg.addFloat32(static_cast<float>(value));
}

void MCPBridge::sendReply(const juce::String& addressPattern, const juce::Array<juce::var>& args)
{
    if (!canReply()) return;

    juce::OSCMessage msg { juce::OSCAddressPattern(addressPattern) };
    for (auto const& v : args) {
        if (v.isInt() || v.isInt64()) {
            msg.addInt32(static_cast<juce::int32>(static_cast<juce::int64>(v)));
        } else if (v.isDouble()) {
            addReplyNumber(msg, static_cast<double>(v));
        } else {
            msg.addArgument(v.toString());
        }
    }
    sender.send(msg);
}

void MCPBridge::sendReply(const juce::String& addressPattern, float val)
{
    if (!canReply()) return;

    juce::OSCMessage msg { juce::OSCAddressPattern(addressPattern) };
    addReplyNumber(msg, static_cast<double>(val));
    sender.send(msg);
}

void MCPBridge::sendReply(const juce::String& addressPattern, const juce::String& str)
{
    if (!canReply()) return;

    juce::OSCMessage msg { juce::OSCAddressPattern(addressPattern) };
    msg.addArgument(str);
    sender.send(msg);
}

void MCPBridge::sendRawReply(const juce::String& addressPattern)
{
    if (!canReply()) return;

    juce::OSCMessage msg { juce::OSCAddressPattern(addressPattern) };
    sender.send(msg);
}

// ── Fork night C: a THING dragged between widgets (MCPBridgeThingDrag.h, Source/Mcp/McpThingDrag.h) ─────────────────────────────────
// Message thread (the ask pump). Each `ai-drag start` goes to the GUI, which arms it only for the widget that holds the mouse right now; a
// start nobody takes is answered at once with `dragged <source> <kind> <id> none` (the source never waits for an answer that never comes).
void MCPBridge::pumpThingDrags()
{
    if (!widgetAsk || !processor) return;
    auto& drag = widgetAsk->drag;
    mcp::drag::Start start;
    for (int popped = 0; popped < mcp::drag::kQueueSlots && drag.queue.pop(start); ++popped) { // bounded: a source that starts again from its `none` waits a tick
        bool const armed = thingDragSinkForTests ? thingDragSinkForTests(start) : processor->getMcp()->gui().startThingDrag(start);
        if (armed) continue;
        mcp::drag::OutAtom words[mcp::drag::kMaxOutAtoms];
        int const n = mcp::drag::draggedWords(start, 0, words, mcp::drag::kMaxOutAtoms);
        McpHost::PdLockScope const lock(*processor);
        mcpSayOnAiDropLocked(words, n);
    }
    unsigned const malformed = drag.queue.takeMalformed();
    unsigned const full = drag.queue.takeFull();
    std::int64_t const now = mcpAskNowMs();
    if ((malformed || full) && now - drag.loggedMs >= kMcpDragLogGapMs) {
        drag.loggedMs = now;
        juce::StringArray parts;
        if (malformed) parts.add(juce::String(malformed) + " that did not parse (start <ptr> <kind> <id> [<payload>...] or took <target> <source>)");
        if (full) parts.add(juce::String(full) + " while the drag queue was full");
        auto const line = "ai-drag: dropped " + parts.joinIntoString("; ");
        McpHost::PdLockScope const lock(*processor);
        post("%s", line.toRawUTF8());
    }
}

bool MCPBridge::deliverThingDrop(mcp::drag::Start const& start, std::uint64_t target, double x, double y)
{
    if (!processor || !widgetAsk) return false;
    auto& queue = widgetAsk->drag.queue;
    mcp::drag::OutAtom words[mcp::drag::kMaxOutAtoms];
    McpHost::PdLockScope const lock(*processor);
    bool taken = false;
    if (target != 0) {
        queue.clearTook();
        int const n = mcp::drag::dropWords(start, target, x, y, words, mcp::drag::kMaxOutAtoms);
        if (n > 0 && mcpSayOnAiDropLocked(words, n))
            taken = queue.takeTook(target, start.source); // the target said `took` inside its handler, or it did not
        queue.clearTook();
    }
    int const n = mcp::drag::draggedWords(start, taken ? target : 0, words, mcp::drag::kMaxOutAtoms);
    mcpSayOnAiDropLocked(words, n);
    return taken;
}

bool MCPBridge::thingDragBound() const
{
    return widgetAsk && widgetAsk->drag.receiver != nullptr;
}

void MCPBridge::setThingDragSinkForTests(std::function<bool(mcp::drag::Start const&)> sink)
{
    thingDragSinkForTests = std::move(sink);
}
