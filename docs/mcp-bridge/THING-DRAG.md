# Play mode and the thing drag (fork night C, 2026-11-30)

For the widget tracks (ai.midi5, ai.kitchen, then every ai.* widget). Pictures in the MCP repo: `docs/research/ai-midi-face-v5/v55-play-mode.png`
(Play), `v45-ai-wires` (drag to play, wire to keep), `v57-where-things-live` (her own things move, the toy box copies).
C++: `Source/Mcp/McpPlayMode.h`, `Source/Mcp/McpThingDrag.h` (both unit-tested), `Source/Mcp/CanvasMcpPlay.cpp` (GUI),
`Source/Pd/MCPBridgeThingDrag.h` (the `ai-drag` receiver), the hook `mcp::luaMouse` in `Source/Objects/LuaObject.h` (SEAM.md, tag `playMode`).

## Part 1: Play mode (nothing to do in Lua)

Play = Run + two hand moves, and it exists only while this PlugData's MCP bridge serves (with Alphi; a plain session keeps its Run).
A canvas in Run shows a small yellow **Play** badge in its bottom-left corner (fixed screen size); a click turns
Play off (the badge then reads **Run**, paper) and on again. On by default, for this run of PlugData; nothing is written into a patch or the
settings. Edit, Ctrl+E, the Edit/Run button and presentation mode are exactly as before.

1. **Shift-drag on the empty glass** draws a dashed blue band. At the release the boxes it touches are selected, the canvas STAYS in Run (every
   widget, knob and key keeps its mouse, the sound never stops) and the selection pill opens under them with the cursor in it. Enter sends
   (the server gets the selection as from Edit), Escape / a click on the glass / clicking away with nothing typed closes it and the selection
   goes. A Shift-click without a band selects nothing.
2. **An ai.* widget moves by its title strip**: the top 12 px of the box (at most half of a small box). The hand cursor shows there. A press
   in the strip waits: moved more than 4 px = the box follows the pointer and lands at the release (one undo step "Move", Ctrl+Z gives it
   back); let go without moving = the widget gets the press and the release as a normal click, at the release. Widgets: pd-lua boxes whose
   class is `ai-<name>` or `ai.<name>` (`:gfx` too). A widget drawn inside a graph-on-parent wrapper moves the wrapper.

3. **The widget's own chip ("AI...", `ai-ask focus`) and the after-answer tab's words key** open their pill the same way in Play: the canvas
   stays in Run (before, they switched it to Edit and back). Off Play (or in presentation) they behave as before.

What it means for a widget: **keep the top 12 px free of controls that need a press-and-hold or a drag** (a click still works there, it just
arrives at the release). ai.midi5's header starts at y 13: nothing to change.

Why a badge and not a third button in the bottom bar: Play needs no lock state of its own (every upstream check of `locked` is already right
for it), Ctrl+E keeps toggling Edit/Run as she knows it, and the bottom bar (an upstream file) gets no hunk.

## Part 2: drag a thing between widgets

A widget that holds the mouse (she pressed on it in Run) hands PlugData a THING while the button is still down. PlugData draws it under the
pointer, rings the ai.* widget it would land on in yellow, and at the release tells the target and the source on the Pd name `ai-drop`.
Nothing reaches the AI, nothing is saved: a drop is her hand, like a click.

### 2.1 Start (the source)

From `mouse_down` or `mouse_drag` (best: in `mouse_drag` once the pointer left the card by a few px, so a click stays a click):

```lua
pd.send("ai-drag", "list", { "start", self:object_id(), kind, id, ... })   -- ... = the payload, optional
```

| atom | what | rule |
|---|---|---|
| `start` | the word | |
| `self:object_id()` | the source: this object's address, hex digits (the same text `ai-ask focus` sends) | 1..16 hex digits, an optional `0x`, not 0 |
| `kind` | what it is | a slug: `[a-z][a-z0-9_-]*`, at most 16 characters (`card`, `flask`, `take`, `curve`) |
| `id` | which one | a number, or a word of printable ASCII without blanks, at most 32 characters (`3`, `rainy-night`) |
| payload | anything the target needs | at most 16 atoms; numbers, or words (printable ASCII, no blank, none of `; , $ \ { }`, at most 64 characters) |

A start that breaks a rule is dropped WHOLE (never half a thing) and counted in one console line (`ai-drag: dropped ...`, at most every 5 s).

From the start on, **the widget gets no `mouse_drag`** until the release (the ghost is PlugData's). PlugData takes the start only while that
same object still holds the mouse; if she let go before PlugData saw it (the start travels through a 50 ms pump), the source hears
`dragged ... none` at once.

### 2.2 The release (everyone listening on `ai-drop`)

Every widget that takes part listens on ONE name and compares the address in the second atom with its own, as with `focused <ptr>`:

```lua
-- initialize / postinitialize:
self.recv_drop = pd.Receive:new():register(self, "ai-drop", "on_drop")
-- finalize:
self.recv_drop:destruct()
```

PlugData says, in this order, synchronously inside one Pd tick:

```
drop    <target> <kind> <id> <x> <y> <source> [<payload>...]     only when it landed on an ai.* widget
dragged <source> <kind> <id> taken <target>                      when the target answered `took` (below)
dragged <source> <kind> <id> none                                 otherwise (glass, a box that is no ai.* widget, a target that said nothing)
```

then the source's own `mouse_up`, as usual (at the release point, which may be outside the widget).

- `x y`: where it landed, in the TARGET's widget-local unzoomed px, whole numbers (what its `paint` calls 0, 0). The target decides what that
  spot means: its talk line, a selection of notes, the pot.
- A widget may drop onto itself (a card from its drawer into its own talk line): target == source.
- The docked pill (fork night A) lying over a widget's talk line does not block: the drop goes to the widget under it, with its x y.

### 2.3 Taking it (the target)

Inside its `drop` handler, BEFORE it returns, a target that takes the thing says:

```lua
pd.send("ai-drag", "list", { "took", self:object_id(), source })   -- source = the 7th atom of the drop, as received
```

Only then does the source hear `taken`. A target that ignores the kind says nothing, and the source hears `none` and keeps its thing: a card
is never lost because it was dropped on the wrong widget. The source decides what `taken` means (v57): her own card MOVES (it leaves the
drawer), a toy-box tile or a flask is COPIED (it stays).

### 2.4 A complete example (Lua)

```lua
local W = "ai.midi" -- the widget word (ai.midi5 sends ai.midi)

function Widget:on_drop(sel, atoms)
  if sel ~= "list" or #atoms < 5 then return end
  local word = atoms[1]
  if word == "drop" and tostring(atoms[2]) == self:object_id() then
    local kind, id, x, y, source = atoms[3], atoms[4], atoms[5], atoms[6], atoms[7]
    if kind == "card" and self:in_talk_line(x, y) then
      self:set_card_chip(id)                                     -- the card chip of the talk line (at most one, x takes it out)
      pd.send("ai-drag", "list", { "took", self:object_id(), source })
    elseif kind == "flask" and self:over_selection(x, y) then
      self:in_1_potion({ id, "selection" })                      -- `potion <name> selection`: only those notes in that taste
      pd.send("ai-drag", "list", { "took", self:object_id(), source })
    end                                                          -- anything else: say nothing, the source keeps it
  elseif word == "dragged" and tostring(atoms[2]) == self:object_id() then
    local kind, id, result = atoms[3], atoms[4], atoms[5]
    self.dragging = nil                                          -- stop drawing the card as "lifted"
    if result == "taken" and kind == "card" then self:drawer_remove(id) end -- her own card moves
    self:repaint()
  end
end

function Widget:mouse_drag(x, y)
  if self.press_card and not self.dragging and math.abs(x - self.press_x) + math.abs(y - self.press_y) > 6 then
    self.dragging = self.press_card
    pd.send("ai-drag", "list", { "start", self:object_id(), "card", self.press_card.id, "track", self.press_card.track })
    return
  end
  -- ... the widget's own drag
end
```

### 2.5 The three moves of tonight's plan

| move | source sends | target does on `drop` |
|---|---|---|
| a card from the ai.midi5 drawer into the talk line | ai.midi5: `start <me> card <n> [track <t>]` | ai.midi5 (same object): x y inside its talk line rect -> the card chip; `took` |
| a flask from the kitchen rack onto an ai.midi5 selection | ai.kitchen: `start <me> flask <name>` | ai.midi5: x y over selected notes -> `potion <name> selection`; `took` (the kitchen keeps its flask: a copy) |
| a card onto the kitchen pot | ai.midi5: `start <me> card <n> ...` (payload: the card's notes if the pot needs them, <= 16 atoms; else the pot reads the card from the source's state) | ai.kitchen: x y over the pot -> the card as an ingredient; `took` |

### 2.6 The toy box: spell cards from the Copilot sidebar (plan faces-like-midi5 M1)

The Copilot panel's widgets tab shows one row of SPELL CARDS above the widget cards (`Source/Sidebar/CopilotToyBox.h`). They are the MCP
server's `data/cards.json`, sent after every handshake as `/chat/cards <json>` (capability `toy_box`, `Source/Mcp/McpToyBox.h`); the fork
keeps no list of its own. A click shows a card's one line. A card dragged out is a thing like a widget's, with two differences: no pd-lua box
holds the mouse (the panel's card does, `Source/Mcp/McpToyDrag.h`), and its source is the box's own address `70b0c5` (no Pd object):

```
drop    <target> spell <name> <x> <y> 70b0c5          a card let go on an ai.* widget
dragged 70b0c5 spell <name> taken <target> | none     (nobody listens for 70b0c5: the card stays in the box either way, v57 "it copies")
```

A widget that takes a spell (the kit block, ai.midi5: anywhere on the face) answers `took <me> 70b0c5`, puts a spell chip in its talk line
and sends the frame `spell <name>` with its state until the chip's x takes it out; the server reads it and the listener line says which skill
the card plays. A card let go on a Pd box (it becomes the selection) or inside the frame of the selection opens the selection pill there with
the spell chip (white, Alphi's blue square, the name; a click takes it out); Enter sends the words, or `play the card <name>` with none typed,
and `chips [{"kind":"spell","name":"<name>"}]` after the ids on `/pd/ui/prompt` (the server sends a played card down the deep lane). On a
canvas in Run the pill opens only while Play holds. Anywhere else nothing happens.

```lua
-- a widget that takes spells (inside its ai-drop handler, as 2.3):
if kind == "spell" and type(id) == "string" and id:match("^[a-z][a-z0-9%-]*$") and #id <= 32 then
  self.spell = id                                              -- its chip in the talk line, `spell <id>` in its state
  pd.send("ai-drag", "list", { "took", self:object_id(), source })
end
```

### 2.7 Not in this version

- No `hover` words to the target while the thing is over it (PlugData draws the yellow ring on the whole widget; the spot inside is the
  target's decision at the drop).
- A widget's own thing let go onto the floating pill on Pd objects, onto the idea tab ("the wall", v57) or between windows: `none`.
- No fly-back or landing blink animation (v57 "the place it lands blinks once"): the widget can blink its own spot on `drop` / `dragged`.
- A widget inside a NON graph-on-parent wrapper is not a target (its address is the wrapper's: nobody matches, `none`).
- Escape does not cancel a drag yet; letting go on the glass does.
- A canvas synchronise in the middle of a strip move (an AI build) puts the box back where Pd has it until the next drag step; the release
  still lands it at the offset she dragged (Object::isObjectMouseActive is private upstream: no hook spent on it).
- Trust: any pd-lua box that holds the mouse may start a drag, and any object in the process may say `took`; this is in-process trust,
  like `ai-ask`. Nothing of it reaches the AI.
- A start that arrives (50 ms pump) after she let go and pressed the SAME widget again binds to the new press (it is matched by address
  only). Rare; the widget sees `dragged` for a thing it started, so nothing is lost.
- A key on the canvas while a Play selection is up (the pill does not have the keys) ends the selection; Escape is used up, any other key
  goes on to the patch as in Run. Arrow keys never move boxes in Run.
