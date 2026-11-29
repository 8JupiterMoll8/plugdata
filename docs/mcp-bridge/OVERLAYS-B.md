# Overlays B (fork night B, 2026-11-29)

Pictures: `mcp-server/docs/research/ai-midi-face-v5/v37-tweak-tags.png`, `v39-overlays.png`, `v45-ai-wires.png`. Branch
`feat/overlays-b-2026-11-29` (from night A's `feat/pill-talkline-2026-11-29`). Server side: mcp-server branch
`feat/overlays-b-server-2026-11-29`.

## 1. Tags append: her notes are never wiped (capability `ai_annotate_merge`)

`/pd/ai_annotate <canvas> <corrId> <jsonArray> [mode]`

| mode | what stays on the canvas |
|---|---|
| (none), `replace` | today's meaning: the list replaces every note, the artist's too (older servers, unchanged) |
| `replace_ai` | every AI tag is replaced by the list; the artist's own notes (kind `artist`) stay. `[]` clears only the AI's tags |
| `merge`, `append` | keyed: an item replaces the AI tags of its key (`key`, else `target`); an item with a key/target and no `text` removes them; everything else stays. Her notes are never touched, not even on the same box. At most 32 AI tags stay (the oldest AI tag goes) |
| anything else | refused, nothing changes: reply `-1 "error: unknown annotate mode ..."` |

Item fields: `target` or `x`/`y`, `text`, `kind`, and new: `key` (the merge key, up to 128 chars) and `greyAfterMs` (when the tag
turns grey; default 60000, `0` = never, otherwise 5 s .. 1 h). In `replace_ai` and `merge` an item of kind `artist` is drawn as
`info`: the AI never writes in her hand. Reply as before: `<placed count> <json details>`; a detail carries `key` when given.
Rules: `Source/Mcp/McpTagBook.h` (`applyTagEdits`), tests `Tests/mcp/tag_book_test.cpp` and `runTagMergeCases` in
`Tests/mcp/bridge_handler_tests.cpp`. The edit runs under the overlay lock as one step, so a note she adds meanwhile is kept.

Server (mcp-server `src/services/canvas-tags.ts`): with the capability an auto tag goes out alone in `merge`, keyed
`tool:<box>`, its life as `greyAfterMs`; removals are `{key, text:""}`; no moodboard guard (the fork keeps her notes); an
explicit `analyze_patch(annotate)` goes as `replace_ai`. Without the capability: today's whole merged list and the guard.

## 2. Tags grey with age; calm

An AI tag is drawn grey (its words in grey, its shape at 45 %) once it is older than its `greyAfterS` (60 s by default). Hovering
it shows it whole. Her notes never grey. One one-shot timer repaints the canvas at the next grey moment (`armTagAgeTimer`);
nothing loops.

Calm (the overlay panel's switch, settings key `overlays.ai_calm`): every AI tag but the newest is grey; the regions, ghosts and
the AI state marks are drawn at 40 % (a "wrong" mark stays whole). Her notes are not calmed. The AI cannot read or set calm
through `/pd/get_overlays` / `set_overlays` yet.

The note editor and the close cross find a note by its `uid` (review H1): a merge reorders the list, so an index alone could
have written her keystrokes onto an AI tag.

## 3. A measurement writes its own tag (capability `measure_tag`)

`/meter/read <corrId> <gen> tag <canvas> <tempId>` (the tail may also follow `<corrId>` directly). After the window closes the
bridge merges a tag on that box under the key `tool:<tempId>` (the same key as the server's auto tags, so the newest word on a
box wins, and her notes stay). The words come from this window's numbers only (`McpTagBook.h measuredTag`): the master out's
peak (all that played in the window, said as such), `fired: master -12 dB` (kind `fact`), `fired: master -70 dB, under -60`,
`fired: master silent` (at or under -100 dB), or `fired: not measured` (kind `guess`) when no audio block ran. Reply arg 22:
`1` = posted for a box that is there now, `0` = the canvas or the box is unknown or the tail is short; absent when no tag was asked.

The server does not call it yet: `monitor_signal_flow(action:'measure', target)` can add the tail when the capability is there.

## 4. The overlay panel, sorted by meaning

The eye button's popup: the AI column is "Alphi on the canvas", with the calm switch first, then:
HIS IDEAS: Ghosts; WHAT HE DID: Tags (was Notes), Marks (was Markers), Steps (was Cinema HUD); STRUCTURE: Groups (was Regions);
YOURS: Pictures (was References), Sketch (off in the code). The same settings bits and keys (`edit`/`lock`/`alt` masks); only the
order, names and tooltips changed. Not done: the picture's new meaning of the three icons (who sees / may draw / wipe) and
"Regions and Notes ignore their switch" (they still show whenever the AI drew some).

## 5. The AI cord

A cord leaving an ai.* object's LAST outlet is drawn in Alphi's blue (`#143D9E`, `#5B86F0` on a dark canvas); the last inlet and
the last outlet of an ai.* object are blue ports. An ai.* object = a class or abstraction name starting `ai.` or `ai-` (after any
library path). Selected or hovered cords keep PlugData's colour; a spotlight's fade still applies. Only drawing: the patch file
stays a plain Pd `connect`. Rule: `Source/Mcp/McpAiCord.h` (test `Tests/mcp/ai_cord_test.cpp`); hooks `MCP-HOOK(aiCord)` in
`Connection::render` and `Iolet::render`. Note (night item 14): ai.midi5's last outlet is "Alphi's lane" (note answers), so it is
blue; ai.kitchen's only outlet (the potion) is blue; ai.draw's last outlet (`track <n> <value>`) is blue.

## 6. The console symbol leak

`McpHost::consoleMessage` interned every console line as a Pd symbol for `[r #plugdata_mcp_console]` (Pd never frees one).
Now at most 4096 distinct lines (cut to 240 bytes at a UTF-8 boundary) are interned; later new lines arrive as one fixed word.
`Source/Mcp/McpSymbolBudget.h`, test `Tests/mcp/symbol_budget_test.cpp`.
