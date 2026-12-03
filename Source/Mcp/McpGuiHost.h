/*
 // The GUI side of the MCP bridge (Plan 3 P3.2 S6). MCPBridge talks to the plugdata
 // GUI (editors, canvases, tabs, dialogs) only through this interface; the GUI
 // headers are included by Source/Mcp/GuiHost.cpp alone. No plugdata GUI type
 // appears in a signature: canvases are named by their t_canvas*, objects by t_gobj*.
 //
 // Threads. Every method is for the JUCE message thread (cpuUsage excepted). The
 // bridge reaches it from other threads only through McpHost::onMessageThread,
 // mcpLiveBounds / mcpFetchGuiFacts or a posted callAsync (Plan 3 P3.4 S3).
 */
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Mcp/McpTabSplit.h"
#include "Mcp/McpVisibleTab.h"
#include "Mcp/McpWidgetFocus.h"
#include "Mcp/McpThingDrag.h"

extern "C" {
#include <m_pd.h>
}

class PluginProcessor;

class McpGuiHost {
public:
    virtual ~McpGuiHost() = default;

    // ── Canvas views ────────────────────────────────────────────────────
    // Selectable bounds of the first object component per gobj, in the view that
    // shows `cnv`; nullptr when no view shows it. Never opens a tab.
    // Callers on other threads go through mcpLiveBounds / mcpFetchGuiFacts (P3.4 S3).
    using LiveBounds = std::unordered_map<t_gobj*, juce::Rectangle<int>>;
    virtual std::unique_ptr<LiveBounds> liveObjectBounds(t_canvas* cnv) = 0;

    // Zoom and viewport of the view that shows `cnv`; empty when none does.
    struct ViewState {
        float zoom = 1.0f;
        bool hasViewport = false;
        juce::Rectangle<float> viewArea;
    };
    virtual std::optional<ViewState> viewState(t_canvas* cnv) = 0;

    // Finds the view of `cnv`, opening a tab for it when no editor shows it.
    virtual bool ensureView(t_canvas* cnv) = 0;
    // ensureView, then repaint it.
    virtual void repaintView(t_canvas* cnv) = 0;
    // ensureView, then repaint only the band its HUD card is drawn in (/pd/ai_hud updates).
    virtual void repaintHud(t_canvas* cnv) = 0;
    // Repaints every canvas of every editor and invalidates the NVG surface.
    virtual void repaintAll() = 0;
    // Re-measures the box of `g` on `cnv` so a relabel (te_binbuf rewrite) shows its new text. Message thread only;
    // `g` is only compared, never dereferenced (it may be gone).
    virtual void refreshObjectText(t_canvas* cnv, t_gobj* g) = 0;
    // Night 2026-12-03 (/pd/lua_reload): the inspector may hold a box that is about to be recreated; PlugData's own "Reload lua object"
    // hides its parameters first ("prevent potential crash if this was selected"). Message thread only; no editor: nothing to do.
    virtual void hideInspectorParameters(t_canvas* cnv) = 0;
    // Pans (never zooms) the view of `cnv` so freshly created objects are in sight,
    // when one of them landed outside it. Was batch_atomic's frameIfCreateOffscreen.
    virtual void frameCreatedObjects(t_canvas* cnv, std::vector<t_gobj*> const& created) = 0;
    // Overlay bit mask (Constants.h) of the view of `cnv`; ensureView semantics.
    virtual std::optional<int> overlayMask(t_canvas* cnv) = 0;
    virtual void setOverlayMask(t_canvas* cnv, int mask) = 0;
    virtual bool zoomToFit(t_canvas* cnv) = 0;
    // Optionally reselects `targets` (when non-null), then aligns the selection.
    // `mode` is the /pd/align keyword (left, right, hcentre, ...).
    virtual bool alignObjects(t_canvas* cnv, std::vector<t_gobj*> const* targets, juce::String const& mode) = 0;

    // Replaces the view's selection with `objects` (missing ones are skipped).
    struct SelectedObject {
        juce::String type;
        int index = 0;
        juce::Rectangle<int> bounds;
    };
    struct Selection {
        juce::String title;
        std::vector<SelectedObject> objects;
    };
    virtual std::optional<Selection> select(t_canvas* cnv, std::vector<t_gobj*> const& objects) = 0;
    // P11.5 V26: the live selection. `cnv` null: the focused view of the first editor (its canvas may be a
    // subpatch); else the first open view showing `cnv` (canvas = cnv, no objects when none shows it). Message thread.
    struct LiveSelection {
        t_canvas* canvas = nullptr;
        std::vector<t_gobj*> objects;
    };
    virtual LiveSelection liveSelection(t_canvas* cnv) = 0;
    // A widget's chip ("AI..."): if an open view shows `cnv`, selects `box` there (the pd-lua widget, or the box that holds it), brings
    // that view to edit mode and opens its selection pill with the cursor in it (CanvasMcpLayer::focusPillOn). Never opens a tab.
    // False when no view shows `cnv`, the box has no component there, or the pill cannot be shown. Message thread.
    virtual bool focusWidgetPill(t_canvas* cnv, t_gobj* box, mcp::WidgetPillTarget const& target) = 0;
    // Fork night C: a widget's `ai-drag start` (McpThingDrag.h). True = the widget at start.source holds the mouse in a view now and the
    // drag is armed (the ghost follows the pointer, the drop is said at the release: CanvasMcpPlay.cpp). False = nobody holds it. Message thread.
    virtual bool startThingDrag(mcp::drag::Start const& start) = 0;

    // Encapsulate: number of distinct components for `objects`, or -1 when one of
    // them has no component. encapsulate() then wraps exactly those components.
    virtual int countViewObjects(t_canvas* cnv, std::vector<t_gobj*> const& objects) = 0;
    virtual void encapsulate(t_canvas* cnv, juce::String const& name, std::vector<t_gobj*> const& objects) = 0;

    // Connections of the view that touch `box`: src outlet -> dst inlet.
    struct ViewWire {
        t_gobj* src = nullptr;
        int outlet = 0;
        t_gobj* dst = nullptr;
        int inlet = 0;
    };
    virtual std::vector<ViewWire> viewWiresOf(t_canvas* cnv, t_gobj* box) = 0;

    // GUI undo/redo of an already open view (never opens a tab).
    enum class UndoResult { NoView, Empty, Done };
    virtual UndoResult undo(t_canvas* cnv) = 0;
    virtual UndoResult redo(t_canvas* cnv) = 0;

    // ── Screenshot ──────────────────────────────────────────────────────
    struct ScreenshotLabel {
        int x, y, w, h;    // pd coords
        juce::String text; // "name · class" or "class"
    };
    // Called with the t_canvas* of the view that was captured.
    using LabelSource = std::function<std::vector<ScreenshotLabel>(t_canvas* liveCnv)>;
    // Captures the view of `cnv` (or the focused canvas when `cnv` is null or has
    // no view) to a PNG temp file. Returns its path or "error:...".
    virtual juce::String screenshot(t_canvas* cnv, float scale, LabelSource const* labels, juce::String const& correlationId) = 0;
    virtual juce::Image captureGemWindow() = 0;

    // ── Focused canvas ──────────────────────────────────────────────────
    struct ViewportInfo {
        float zoom, panX, panY, width, height, renderScale;
    };
    virtual std::optional<ViewportInfo> focusedViewport() = 0;
    struct SketchInfo {
        juce::String strokesJson;
        juce::Rectangle<float> bounds; // relative to the canvas origin; empty when no sketch
        juce::StringArray selection;
    };
    virtual std::optional<SketchInfo> focusedSketch() = 0;

    // ── Tabs ────────────────────────────────────────────────────────────
    struct TabInfo {
        t_canvas* patch = nullptr;
        juce::String title;
        juce::File file;
        bool focused = false;
        // Split view (capability tab_split): the bar the tab sits in (0 left, 1 right; a view with no split has everything left)
        // and whether its editor shows a split. Additive: a reader that ignores them sees what it saw before.
        int side = 0;
        bool split = false;
    };
    virtual std::vector<TabInfo> listTabs() = 0;
    virtual bool openPatch(juce::File const& file) = 0;
    // Keeps the first tab showing `file`, closes the others; logs each close.
    virtual void closeDuplicateTabs(juce::File const& file) = 0;
    // The first editor's first tab showing `file`.
    virtual t_canvas* findOpenPatch(juce::File const& file) = 0;
    // Matches by full path, file name or title. P11.9 item 1: shows it, then reads back whether the editor's current
    // canvas IS that tab and its view is on screen (McpVisibleTab.h focusOutcome). Empty when no tab matched.
    struct FocusResult {
        juce::String title;
        mcp::visible::Focus outcome = mcp::visible::Focus::NotCurrent;
    };
    virtual std::optional<FocusResult> focusTab(juce::String const& target) = 0;
    // P11.9 item 1: what every editor window shows right now (window showing, plugin mode, the split views), read from
    // the component tree. Message thread only. Empty with no editor (headless, window closed).
    virtual std::vector<mcp::visible::EditorView> visibleViews() = 0;
    struct CloseResult {
        enum Status { NotFound, Dirty, Closed } status = NotFound;
        juce::String title;
    };
    virtual CloseResult closeTab(juce::String const& target, bool force) = 0;
    virtual void setPatchFile(t_canvas* cnv, juce::File const& file) = 0;

    // ── Split view (capability tab_split, PARKED 2026-11-22) ─────────────
    // Puts the named tab (matched as focusTab does) on the left or right split, or goes back to one view (Request::Unsplit takes no
    // tab). The moves are the tab menu's own; what is allowed is mcp::tabsplit::planMove. The caller reads the layout back through
    // listTabs() afterwards. NotFound: no tab matched; Refused: `plan` says why (TooFewTabs, or AlreadyThere / NothingToUnsplit, which
    // the bridge reports as "unchanged", what was asked being already so); Done: the layout changed as asked.
    enum class SplitOutcome { NotFound, Refused, Done };
    struct SplitResult {
        SplitOutcome outcome = SplitOutcome::NotFound;
        mcp::tabsplit::Plan plan = mcp::tabsplit::Plan::TooFewTabs;
        juce::String title;
    };
    virtual SplitResult setTabSplit(juce::String const& target, mcp::tabsplit::Request request) = 0;

    // ── Misc ────────────────────────────────────────────────────────────
    virtual bool showObjectReference(juce::String const& objectName) = 0;
    virtual bool openHelpPatch(juce::File const& helpFile) = 0;
    virtual void clearConsole() = 0;
    virtual juce::Font defaultFont() = 0;
    // Any thread: an atomic the audio side writes (Toolbar::getCPUUsage), no component is read.
    virtual float cpuUsage() = 0;
};

std::unique_ptr<McpGuiHost> createMcpGuiHost(PluginProcessor& processor);
