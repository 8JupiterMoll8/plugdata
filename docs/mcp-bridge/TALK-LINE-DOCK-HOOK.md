# The talk-line dock hook (fork night A, 2026-11-29)

For the widget side (Track 2, `ai-midi5.pd_lua`): how a widget makes PlugData lay its text field exactly over the widget's own talk line.

## The message

The widget already sends this when the artist starts a sentence:

```lua
pd.send("ai-ask", "list", { "focus", WIDGET, self.rev, self:object_id() })
```

To dock, append the talk line's rectangle and, optionally, the subject chip:

```lua
pd.send("ai-ask", "list", { "focus", WIDGET, self.rev, self:object_id(),
                            x, y, w, h,                -- the talk line, widget-local px, UNZOOMED (what pd-lua paint uses)
                            "subject", "9", "notes:" }) -- optional: the chip's words (shown, never sent to the AI)
```

- `x y w h`: numbers; x, y >= 0; 40 <= w <= 4096; 12 <= h <= 512. Rounded to whole px. The origin is the widget's own top-left
  (the pixel pd-lua's `paint` calls 0, 0); the canvas zoom and scroll are applied by PlugData.
- `subject <words...>`: printable ASCII, joined with single blanks, cut at 24 characters. It is only drawn (the yellow chip at the
  left of the line); it never reaches the AI's prompt (review M4 of the widget-ask plan: no free text from a patch into a prompt).
- Anything that does not parse (missing numbers, out of range, a symbol where a number belongs) = the old behaviour: the floating
  pill under the widget. The focus itself is never refused because of the tail. An older fork ignores the tail.

Parsed in `Source/Mcp/McpPillDock.h` (`pillDockParse`, unit test `Tests/mcp/pill_dock_test.cpp`), read on Pd's dispatch path in
`Source/Pd/MCPBridgeWidgetAsk.h` (no lock, no allocation), carried in `WidgetPillTarget::dock` to the canvas.

## What PlugData does with it

- The widget is selected (as today), the canvas leaves run mode (as today), and the pill opens as ONE LINE exactly over that rect:
  `+` | the subject chip | the field (cursor, bold 13 px) | quick / deep | `Enter`. While it listens to the keys it is white with a
  yellow ring; at rest it is paper and shows Alphi's last sentence (never an empty box).
- If the widget is moved while the line is open, the line follows (checked on the pill animator's tick; bounds are set only when the
  widget actually moved).
- Enter sends the words with the widget as the selection (the same `/pd/mcp_prompt` path as today); Enter on no text = "complete
  it" (`ask <ptr>` back to the widget, as today); Esc closes and gives run mode back.
- The widget hears `focused <ptr>` as today. PlugData does not tell the widget when the line closes (as today): the widget should
  stop drawing its own "typing" state on its next press, ask or after a timeout, the way the bubble does now.

## What the widget should draw

Keep drawing its own talk line (his sentence, chips) when the pill is not open; the pill covers the same rect while she types, so
the two look like one line. The widget's own rect numbers in the v61 sheet: x 14, y 280 (or the slot it uses), w 432, h 24.
