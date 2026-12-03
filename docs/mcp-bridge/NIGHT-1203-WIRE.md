# Night 2026-12-03 (fork track 2): the wire formats the server sends next

Everything here is optional and additive. An old payload (what the server sends today) keeps working and looks as before.
JUCE-free rules: `Source/Mcp/McpTagFace.h` (tests `Tests/mcp/tag_face_test.cpp`), `Source/Mcp/McpLuaReload.h`, `Source/Mcp/McpAnswerSubject.h`.

## 1. /pd/ai_annotate: the v37 "little tags on the box" fields

`/pd/ai_annotate <canvas> <corrId> <jsonArray> [mode]` is unchanged (modes replace | replace_ai | merge). Each item may carry, besides
`target` | `x`,`y`, `text`, `kind`, `key`, `greyAfterMs`:

| field | type | meaning |
|---|---|---|
| `title` | string, 80 bytes | the BOLD first line. `text` then becomes the second line. |
| `param`, `before`, `after`, `unit` | `param`/`unit` string (24 / 8 chars); `before`/`after` number or string | when `title` is absent and `after` is present the bold line is composed: `cutoff 900 → 2400 Hz` (`param before → after unit`; no `before`: `cutoff 2400 Hz`; no `param`: `-18 → -12 dB`). Numbers are written short: `2400`, `0.35`, `-18` (3 decimals at most, no exponent). No `after`: nothing is composed. |
| `measured` | boolean | `true`: the black MEASURED strip stands under the card. `false`: explicitly not measured. Absent: not said. Only a JSON boolean counts (`"yes"` is nothing). |
| `lifeMs` | number, 1000..3600000 | a bar runs out under the tag; when it is out the tag leaves the canvas ("solo 30 s"). |
| `mark` | `"stop"` | a red frame on the target box and a dotted line below it, with `markLabel` (default `silent from here`, 40 chars) beside it. |
| `markTo` | tempId | the box the dotted line runs to (else 40 px down). An implausible id is no target. |
| `watch` | boolean | the tag watches its box (see "her edit"). Default: true for a tag on a box (`target`) that is a card or says `changed`; a tag at x, y never watches. |

**Shape = meaning** (canvas tags): `kind` `changed` / `change` = yellow square, `warn` = red triangle, `info` = blue circle. The other words keep
their shapes: `fact` filled blue square, `guess` outline blue square, `proposed`, `look` (yellow triangle), `ask`, `step`; `artist` is her plain note; an
unknown or empty kind is a guess (never shown as measured). The Copilot panel and the card keep language A.

**A tag is a CARD** (white, ink frame, hard shadow, a bar in the kind's colour on the left, bold line, second line) when it carries any of `title` /
`param`+`after`, `measured`, `lifeMs`. Otherwise it is the plain text tag of today, of the old size. Rules (all in `tagLookOf`):
- `measured:true`: the MEASURED strip. Never a strip for `false` or an absent word.
- kind `changed` and not measured (`false` or absent): a **dashed pale** tag with a hollow square. Defaults the server may leave out: title `changed`,
  second line `not measured`. "No measurement, no number": the server decides whether to send numbers on such a tag.
- after `greyAfterMs` (default 60 s): the card is grey and the strip reads `1 MIN AGO` (`2 MIN AGO`, `2 H AGO`; under a minute `MOMENTS AGO`); an
  unmeasured card has no strip to age.
- `lifeMs`: the bar runs out at five frames a second; at the end the tag is removed by the canvas.
- Text and the × only. No chip row.

**Her edit.** A tag with `watch` takes the box's text at its first look (a few hundred ms after it is placed) and looks again twice a second. When
the text is no longer that and the AI did not change it (the engine's own marks of a retype / relabel since the tag), SHE did: the tag leaves and a red
note `you turned it to <the new word>` (red frame on the box) stays 6 s. Object and message boxes only (their text); a number box (atom) or a slider is never watched, its value is not its text.

**Reply details** (`/pd/ai_annotate/reply/<corrId> <count> <json>`): each placed tag may now also carry `title`, `measured` (bool), `lifeMs` (int),
`mark`, `watching` (true). A tag that landed as plain text (an old payload) carries none of them, so the server can tell a card from plain text.

## 2. /pd/lua_reload: PlugData's own "Reload lua object" for one box

`/pd/lua_reload <canvas> <corrId> <tempId>` (capability `lua_reload`, wire schema row added to `docs/protocol/v2-schema.json`: class mutate, effect
patch, async). Message thread, Pd lock; the box is resolved at the moment of use. Sends `reload` to the `pdluax` / `pdluaxjit` loaders, then recreates the
box from its text (as `Interface::recreateTextObject`); its cables are kept by Pd, its tempId follows the new box. Needs a live pd-lua box on a canvas
that is on screen. The recreation is an undo step of Pd's own (as the menu's).

Reply `/pd/lua_reload/reply/<corrId> <one JSON string>`:
`{ok, reason, tempId, class, reloadSent, recreated, classReplaced, boxReplaced, cablesKept, cordsBefore, cordsAfter, idKept}`.
`ok` only when the box is PROVEN recreated (a new Lua class, or a new box: the allocator may hand the old address back, so the pointer alone proves
nothing), the cable count is as before and the tempId names the new box. `reason`: `ok` | `no_canvas` | `no_box` | `not_lua` | `not_visible` |
`recreate_failed` | `box_lost` | `class_not_created` (the script no longer loads: Pd left an error box) | `unproven` | `cables_lost` | `id_lost`.
`reloadSent:false` means no loader was bound (the box is still recreated from the script on disk).

## 3. No wire (fork behaviour only)
- The canvas robot is quiet while a widget speaks: a widget's talk line (an askable ai.* widget she selected or docked the pill in) or an ai.answer (selected, or
  one `/pd/widget_call` put an answer on with ghost / ghostn / ghostname since the prompt went out) is the subject of the turn: the after-answer view draws the
  head only, no bubble and no keep / no / another / words row.
- Zoom to fit frames the selection when something is selected, else all objects (menu, status bar and the MCP viewport fit).
