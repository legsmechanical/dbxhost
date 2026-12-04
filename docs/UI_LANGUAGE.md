# UI Language

The normative spec for the 128×64 1-bit display and the pad/button LEDs.

This is **adapted from what exists**, not invented. Every number here was read out of
`davebox/ui/ui_movy.mjs`, `davebox/ui/ui_cells.mjs`, `davebox/ui/ui_constants.mjs`, or
`src/shared/menu_layout.mjs` — the canvaskit v27 chassis davebox already runs. Where the code
disagrees with itself, this document says which side is normative and marks the other as a
**deviation** to be retired, rather than pretending the language is already uniform.

**Why now:** presentation is being centralized so that visual polish is a single late pass rather
than a rework of every screen. A spec that describes reality is what makes that possible; a spec
that describes an aspiration would just be a third idiom.

## 0. The rule that makes the rest cheap

**New and rebuilt screens compose from shared primitives. They do not call `set_pixel` /
`fill_rect` / `print` directly.**

`ui_movy.mjs` is the reference model: pure drawing, no state access, callers pass
precomputed cell descriptors — which is why it also loads standalone in node for the off-device
previewer (`davebox/tools/preview_movy.mjs`) and the screen/widget renderers
(`tools/render_screens.mjs`, `tools/render_widgets.mjs`, sharing `tools/render_fb.mjs`).

⚠ **"No imports" is now "no DEVICE imports".** `ui_movy.mjs` imports exactly two pure siblings —
`ui_fonts_pp.mjs` (glyph tables) and `ui_anim.mjs` (a caller-owned animation store). Neither has a
device-absolute specifier, state, or a host global at module scope, so the property the rule exists
for is intact. Anything else it imports must clear the same bar.

⚠⚠ **ANIMATION TAKES TIME AS AN ARGUMENT. NO DRAW PATH READS THE CLOCK.** `ui_anim.mjs` is the
store and `now` is always passed in. A widget calling `Date.now()` would make every offline render
in `davebox/tools/` non-reproducible at once — see the warning below, which is the same failure
already paid for once. ⚠ And **a value ARRIVING is not a value CHANGING**: reads land one key per
tick, so a page spends its first ticks with values absent and rendered as placeholders ("--" has an
ordinary width; shape 0 is an ordinary waveform). Recorded as a first sighting, the real value then
arrives as a *transition* and the whole page animates itself in from values nobody set.
`observeLanded` refuses that, and it can only do it from the **raw** value — every token a widget
animates is derived, and every derivation is total.

⚠⚠ **AN OFFLINE RENDER IS NOT REPRODUCIBLE UNLESS YOU FREEZE THE CLOCK.** A time-dependent
renderer makes the same page produce two different pictures depending on when you ran it, and a
before/after PNG diff taken without pinning it is pure noise — that reported eight manual screens as
"changed" by a style port that changed none of them. Use `freezeClock()` from `render_fb.mjs`.
The two readers are `drawKitPageBar` (its active segment blinks off `Date.now()/375`) and the latch
frame. The rule is about the class, not those two: a renderer that starts reading the clock must not
silently rot the manual. Anything built to that shape can be restyled once
and change everywhere. Anything that draws directly has to be found and edited by hand.

Screens absorbed from the host get rebuilt against these primitives from day one. Structurally
on-language beats visually finished — the styling pass comes later and reaches all of them.

## 1. Canvas

- **128 × 64, 1-bit.** `1` = lit (white), `0` = unlit (black). No grey, no alpha.
- **Drawing surface**: the host globals `clear_screen()`, `print(x,y,text,color)`,
  `text_width(text)`, `set_pixel(x,y,v)`, `fill_rect(x,y,w,h,v)`, `draw_rect`, `draw_line`.
  The object form (`display.fillRect`, …) is an alias; **prefer the bare globals** — that is what
  the whole tree uses, and mixing the two buys nothing.
- **There is no XOR primitive.** "Flashing" is time-gating which of two solid states is drawn this
  frame (`ui_movy.mjs` blinks the active page segment off `Date.now()/375`, ≈1.3 Hz). Do not
  reach for an inversion trick that does not exist.
- **Inverse video is the only compositing idiom**: `fill_rect(...,1)` then print in `0`. It is the
  selection grammar, the touch feedback, and the button-pressed state — see §6.

⚠ `ui_movy.mjs` re-implements `rectOutline()` from four `fill_rect` calls rather than calling the
host's `draw_rect`, and `plotLine()` rather than `draw_line`, so 1-bit geometry stays exact.
**Normative: keep using the movy helpers** inside movy-family screens. This is deliberate, not an
oversight.

## 2. Fonts

Caps-only is the default assumption. Three of the five fonts have no real lowercase.

| Font | Print / measure | Metrics | Use |
|---|---|---|---|
| **Header** | `hdrPrint` / `hdrWidth` / `fitHdr` | 6×6 monospace, caps + digits | Header bar, overlay rows, section picker |
| **Label** | `mvPrint` / `mvWidth` | 5px tall, proportional, −1px tracking | Free text on movy screens |
| **4×5 label** | `fontPrint4x5` / `fontWidth4x5` / `fit4x5` | 5 rows, proportional (I is 1px, W is 5), **CAPS ONLY** | Cell label strips (§3), enum squares, opaque boxes, hint pills |
| **Micro** | `pf3Print` / `pf3Width` | 5×3, force-uppercased | Enum squares — where words must fit a 20px box |
| **Big numeric (ported)** | `fontPrintBigNum` / `fontWidthBigNum` / `bigNumCanDraw` | 11 rows, 2px stems. **12 glyphs: `0-9 + -`** | `valsq`, whenever the value is purely numeric |
| **Big numeric (davebox)** | `bigPrint` / `bigWidth` / `bigFit` | `MV_BIG_H = 11`, `BIG_GAP = 1`, condensed variant | The **fallback** for any `valsq` with a letter in it |
| **4×5 label** | `fontPrint4x5` / `fontWidth4x5` / `fit4x5` | 5 rows, proportional (I is 1px, W is 5) | Enum squares, opaque boxes, footer hints |
| **Tamzen 6×12** | `fontPrintTamzen` / `fontWidthTamzen` | 7 rows | 🟠 **Dormant** — the header mockup only (§4) |
| **MCUFONT 5×5** | `pixelPrint` / `pixelPrintC` | 5×5 on a 6×6 grid | Dialog chrome in `ui_dialogs.mjs` |
| **Host built-in** | `print` / `text_width` | nominally 5×7; `LIST_LINE_HEIGHT = 9` | The shared menu list |

**Measure, never estimate.** Every font ships a paired `*Width()` that walks the glyph table and
sums real advances. `text.length * charWidth` is wrong for four of the six and will silently
overflow the cell.

⚠ **The limit is often smaller than the screen.** `drawKitHeader` fits to `SCREEN_W - 4` = **124px**,
not 128. A title measuring 125px loses its last character with nothing to say so. (Measured
2026-08-13: `TRACK [5] SETTINGS` = 125px; an earlier `MOVE 2 - TRACK CONTROL` = 153px and never fit
at all.)

### 2.1 Coverage differs BETWEEN fonts — probe before using a character

"Caps-only" is the default assumption, not a guarantee, and the exceptions are per-font. Established
by probing the glyph tables (2026-08-13), not by reading comments:

| | Header (`hdrPrint`) | Label (`mvPrint`) |
|---|---|---|
| true lowercase glyphs | **`d`, `t`** | **`y`** |
| square brackets `[` `]` | **ABSENT** — advance, draw nothing | present |
| punctuation with ink | `! # % ( ) + , - . / : < > ?` | wider |

Two consequences, both seen on hardware:

- **Mixed-case text renders with a few odd letters.** Every other lowercase letter already maps to
  its capital, so only these show — and the result reads as a typo, not a style. `Track to` drew as
  "TRACK tO", `Generator` as "GENERAtOR", `Poly` as "POLy".
  ⇒ `drawKitList` and `drawKitHeader` **uppercase before measuring or printing**. That is a **visual
  no-op for every other character**, so it can only ever correct these glyphs and no caller has to
  remember. Prefer this to uppercasing at each call site.
- **A missing glyph is silent.** `[` and `]` in a header advance the cursor and draw nothing, so
  `TRACK [5] SETTINGS` came out as `TRACK 5  SETTINGS` with a hole. Use `( )` in the header; the
  label font has square brackets, which is why the row edit indicator `[VALUE]` is unaffected.

**How to probe:** count `fill_rect`/`set_pixel` calls while printing a single character — zero means
the glyph is blank. A throwaway `tests/js/test_zz*.mjs` importing `ui_movy.mjs` does it in seconds,
and a screengrab confirms it on the device.

**Truncation** is hard-clip from the end, no ellipsis:
`fitHdr(t, maxW)` drops trailing characters until `hdrWidth(t) <= maxW`. The big font instead
**degrades tier by tier** — normal spacing → condensed → give up and fall back to the label font
(`bigFit`) — because a clipped number is a *wrong* number, while a clipped word is still readable.
The one true `…` in the tree is `truncLabel()` in `ui_dialogs.mjs`; treat that as dialog-local.

⚠⚠ **THE PORTED BIG FACE IS TWELVE GLYPHS, AND THE FALLBACK IS NOT OPTIONAL.** It carries the
digits, `+` and `-` — everything upstream's big-number cell can emit — while davebox's `valsq` also
draws note names (`E 3`), percentages and short enum text. `bigNumCanDraw()` must be asked about the
WHOLE string before the face is chosen: drawing a missing glyph as nothing would silently turn
`C1 36` into `1 36`, which is a different value rather than a worse-looking one.
⚠ Provenance, stated rather than assumed: movy rasterised that table from an OTF it does not
vendor, identified only as "Nokia". The bitmap is MIT via movy; the face it came from is not
verified. Josh accepted this on 2026-08-29 — an earlier pass of the campaign had declined it on
exactly this ground.

⚠ The header font is caps-only **except** for two hand-carved lowercase glyphs, `d` and `t`
(`ui_movy.mjs:60-67`). They exist so musical suffixes read correctly: a capital `D` stripped of its
diagonal reads as `0`, which turns `1/64d` into `1/640`. Do not "tidy" them away.

## 3. The cell grid

The parameter-page chassis: **4 columns × 2 rows = 8 cells**, one per hardware knob (CC 71–78).

```
hdr   0-7   filled bar, 6-row glyph at y=1     MV_HDR_H = 8
dark  8     ⚠ load-bearing, see below
bar   9     page indicator                     MV_BAR_Y = 9
gap  10
w0   11-25  widgets row 0                      MV_ROW0_Y = 11, MV_KH = 15
lbl0 26-32  labels row 0                       MV_LBL0_Y = 26, MV_LBL_H = 7
gap  33
w1   34-48  widgets row 1                      MV_ROW1_Y = 34
lbl1 49-55  labels row 1                       MV_LBL1_Y = 49
rule  56    footer separator                   MV_RULE_Y = 56
ftr  57-63  hint pills                         MV_FOOTER_Y = 57, MV_FOOTER_H = 7
```

⭑⭑ **RE-CUT 2026-08-29 TO BUY THE FOOTER, and this SUPERSEDES the canvaskit v27 map** — which had
no room for one: its bottom label strip ran to row 63. There is one vertical map, and it is this.
*(The retired v27 numbers, for reading old commits: `MV_ROW0_Y = 14`, `MV_LBL0_Y = 30`,
`MV_ROW1_Y = 41`, `MV_LBL1_Y = 57`, `MV_KH = 16`, and no footer.)*

- **The rows came from the WIDGET BOX, 16 → 15, which is free.** A viz body occupies
  `rowY+1..rowY+13` and a framed box is 15 tall, so 15 is all either ever needed — it is upstream's
  `BOX_H` exactly, and every widget here was already drawing inside it.
- ⚠⚠ **The label band stays 7 and MUST stay odd.** It is the obvious place to find two more rows
  and it is the wrong one: 5 glyph rows centred in an *even* band leave no clear row on one side,
  so a TOUCHED cell — which inverts the strip — has its letters running into the top edge of their
  own highlight and the whole strip reads as a smudge. Upstream cut it to 6, saw that on hardware,
  and put it back.
- **The gutters are now EQUAL** (one row above each widget row). They were 4 and 2, which is the
  kind of asymmetry nothing reads as deliberate — it read as one row tight and one loose. One row
  rather than upstream's two, because davebox spends two more rows up top: its header band is 8 (a
  6-row glyph, not a 5-row one) and its bar needs the dark row above it.
- ⚠ **Row 8 is load-bearing.** davebox's header is *always* inverted, so without a dark row the
  page bar butts the filled band and the two merge into one thick smudge.
- ⚠ **`MV_ZOOM_Y` was deliberately NOT re-cut.** It used to coincide with the widget-row top; it no
  longer does. The overlays it positions are modals whose row capacity is tuned against that box,
  and moving them changes how many options fit — a separate decision from making room for a footer.
- ⚠ **The latch frame ends at `MV_FOOTER_Y - 1`,** not at the panel edge. It encloses the *params*,
  which is what it is a frame around; drawn through the pills it reads as corruption. That row is
  `MV_RULE_Y`, so the frame's bottom edge and the rule **share it** — see §3.3.2.

- `MV_CELL_W = 32` → 4 × 32 = 128, **no horizontal gutter**. Columns butt together.
- Widget box `MV_KW = 20` × `MV_KH = 16`, centred in the cell.
- Cell *k*: `col = k % 4`, `rowY = k < 4 ? MV_ROW0_Y : MV_ROW1_Y`. Cells 0–3 top, 4–7 bottom.
- Overlays share one footprint: `MV_ZOOM_X = 32, MV_ZOOM_Y = 14, MV_ZOOM_W = 64, MV_ZOOM_H = 48`
  — a centred 64×48 box starting exactly at the widget-row top, so the value zoom and the picker
  list read as one control rather than two different panels.

⚠ These metrics were pixel-identical to canvaskit v27's vertical map until the 2026-08-29 re-cut
above; they are not any more, and v27 is no longer the reference. **Do not re-derive them per
screen** — import the constants, which is also what keeps a test from pinning a row number that
has moved.

### Widgets

Descriptor kinds, and what each draws (`drawCellWidget` dispatch):

| Kind | Shape | For |
|---|---|---|
| `arc` / `arcbip` | Arc knob, r8 — open track, floating pointer; bipolar adds a centre tick (§3.4) | Continuous values |
| `pill` | Switch pill — ON fills the track and knocks the slug out | Toggles whose two states are literally off/on (§3.3) |
| `hbar` | Two-state bar | ⚠ **No cell emits it.** Kept as a primitive; the split sends every two-state cell to `pill` or `enumsq` |
| `vbar` | Fader — dashed rails, framed dithered column, notched head | Mix / level feel (`fader` cells) |
| `enumsq` | Notched box **sized to its own value**, 4×5 face, one or two lines (§3.5) | Named enums, and two-state cells whose states are words |
| `opaque` | Chevron-broken box, tri-stated *value / NONE / --* (§3.6) | A value you cannot turn — a file, a path, a string |
| `valsq` | Frameless big numeric | Counts, octaves, note read-outs |
| `frac` | Stacked fraction | Musical lengths (`1/16t`) |
| `dirsq` | Direction arrows | Playback direction |
| `wavesq` | One-cycle waveform box | Wave-select cells |
| `xbox` | Framed diagonal cross | "Nothing routed here" |
| `action` | A raised **button** that presses and throws a burst (§3.7) | **True fire-actions only** — see §3.7 |
| `faderail` | Alias of `vbar` | Renderer-only, so the two can be drawn side by side. No cell emits it |

Spans override cells where a shape carries more meaning than eight separate knobs. All four are
**DECLARED by the caller, never detected** — `drawKitCells(cells, touchedIdx, env, filt, eq, samp)`:

| Span | Draws | Declared as |
|---|---|---|
| `env` | ADSR / AD / AR / ASR, geometry derived from the span so a 2-cell AD and a 4-cell ADSR both read correctly | `{ start, count, roles }` |
| `filt` | LP/HP/BP/notch/peak/AP response across two cells | `{ start, cutoffNorm, resoNorm, mode, steep, fill }` |
| `eq` | Two shelves + a bell summed about a dotted 0 dB line | `{ start, count, low, mid, high, fill }` |
| `samp` | Mirrored sample body, playhead, loop brackets, spray fences, base mark | `{ start, count, peaks, pos, basePos, spray, loopStart, loopEnd }` |

⚠ **No auto-detection, ever.** Upstream's viz resolver is engine-side and metadata-corroborated;
davebox has no equivalent metadata, so a renderer that sniffed param names would restyle a page as
a side effect of *renaming a knob*. A bank that wants a graphic says so.

### 3.1 Ghost fill — one treatment, three graphs

The filter response, the EQ curve and the sample body are pictures of the maths. They are allowed
to differ in **shape** and must not differ in **treatment**, so there is exactly one
`fillCurveMass()` and they all call it: a CHECKER (50%) mass between the curve and its zero line,
drawn **before** the stroke (the stroke is solid, the fill is not — reverse them and the lattice
punches through the line). The curve becomes an *area*, which is the reading a musician wants —
how much of the note is loud, how much of the spectrum passes — rather than a boundary to integrate
by eye. Upstream's widget catalog ran this against seven alternatives and it won all four of its
sets; the hairline it replaced ranked 7th–10th.

- **Unipolar** graphs (filter) fill to the FLOOR; **bipolar** ones (EQ) fill to the CENTRE, so a cut
  fills downward. Filling to the floor on a bipolar graph detaches the shape from its own ink.
- **On by default everywhere**, including the filter, since 2026-08-29. It shipped opt-in for one
  commit so that the one curve already live on davebox bank pages could be judged from a render
  first. `filt.fill: false` is the surviving escape hatch; nothing passes it.
- ⚠ The fill goes **under** the stroke, and that is asserted as a pixel SUBSET rather than as an ink
  count: reversed, the checker punches its lattice through the curve and the graph acquires holes
  exactly where it is being read, which no count would notice.
- ⚠ **No notched corners here**, though they are the house idiom for every box. A box's corners are
  a design decision; the corners of a filled curve are DATA — the left edge of a passband, the floor
  a release lands on — and rounding them off misrepresents the parameter.
- ACCEPTED COST: at a high sustain the mass covers most of a 13-row band, and twelve rows of checker
  at true size reads as grey rather than texture. The page gets heavier.

### 3.2 The modulation dot, the `~`, and what is still a mockup

**Modulation dot** (`drawModDot`, cell field `modNorm`): the pointer keeps showing the BASE you
dialled in; a separate five-pixel plus rides the LIVE value. Two values on one knob is the point —
with the pointer chasing an LFO you lose sight of what you set, and turning the knob edits the base,
not what you were watching.

- ⚠ **Drawn even when it coincides with the pointer.** The mark's absence must mean "nothing is
  modulating this", never "the source happens to be at the base right now".
- ⚠ **A five-pixel plus, not a 2×2 block.** An even-sized mark cannot be centred on a pixel, so at
  the cardinal angles it rounds a whole pixel off the track it is meant to be showing. A 3×3 is a
  blob on an r7 knob; one bare pixel is too faint beside a 1px ring and a pointer.
- ⚠ **Inside the ring, never on it** — one pixel of clearance at every angle, or the dot reads as
  lumps growing out of the rim and merges with the ring at the shoulders.
- A span graphic COVERS its cells, so the dot cannot reach them; `samp` carries the same information
  as its own **base mark** (a coarse 2-on-2-off dash, told apart from the solid cursor and the fine
  spray dither by its rhythm), and `faderail` as two stubs outside the rails.

**Label third state** (`modulated`): a four-pixel wave mark left of the label run. It rides the
NAME, not the value — the widget is already showing the value moving; what the strip has to add is
*why*. ⚠ Not drawn on the touched cell, where the strip is answering "what number is this".
⚠⚠ It was a literal `~` character until 2026-08-29, and **the 4×5 face has no tilde** — when the
label strip moved to that face the glyph lookup started returning null, the blitter advanced and
drew nothing, and the third state vanished with no error anywhere. Four pixels is not a font
problem. The same trap applies to the strip itself: that face is **caps-only**, so `drawCellLabel`
uppercases before measuring or printing (§2.1's rule) — a mixed-case abbrev rendered as its first
letter followed by blanks, and the blanks pushed the measured width past the budget so the trim ate
the rest.

**Both are descriptor fields, and davebox sets neither today**, so every shipping cell renders
identically. A bank that gains a modulation source needs a *value*, not a widget.

### 3.3.1 The hint row — every knob-bank page carries one

`drawKitHintRow(MV_FOOTER_Y, hints)` on the bottom seven rows. This is the gap Josh named: stock's
module param pages all carry a footer and davebox's own bank cards did not.

**Who gets one:** the track-view bank cards (`drawKitPage`, including the three Conductor grids)
and sound mode's module editor. **Who does not, in this pass:** the step editor, perf views,
dialogs, the session mixer, REPEAT GROOVE and the AUTO bank — they are not knob-bank pages.

⚠⚠ **THE FLOW BUDGET IS 86px, NOT 128.** `BACK/OUT` is 42px and its room is reserved *first*, so
everything else competes for the remainder — in practice two short pairs, or one long one. A
four-pair row is therefore normal and the drop is not a failure; but the **order** and the **word
length** decide what survives, and both belong to the caller.

| pair | px | pair | px |
|---|---|---|---|
| `JOG BANK` / `JOG PAGE` | 43 | `SHFT TRK` | 41 |
| `CLK ALT` | 37 | `SHFT SECT` | 46 |
| `CLK STEP` | 42 | `SHFT TRACK` | 51 |
| `CLK PRESET` | 52 | `CLK PRESETS` | 57 |

- ⭑⭑ **Every pair names a gesture the input code actually implements**, and the conditional ones
  are conditional because the *gesture* is: `CLK LEGATO` only while CLIP's Legato knob is touched,
  `SHFT SECT` only where the module has more than one section, and
  `CLK PRESET` becomes `CLK BROWSE` on an empty block because that is what the click then does.
  **Never hint a gesture that does not exist** — and never hint one belonging to another screen.
- ⭑ **Order by what has no on-screen trace**, which is why the two rows differ. In sound mode the
  page bar already advertises that the jog walks pages, so `JOG PAGE` goes *last* there; on a track
  card the jog opens a *picker* rather than stepping a page, and it leads.
- **Not hinted, deliberately:** Delete+jog (bank resets), Shift+Delete+jog, Shift+jog-click (latch),
  Mute+click (a VIEW_BLOCKS gesture, one screen up). Destructive or modal-adjacent chords, and a
  hint the fit rule must drop is worse than one never offered.
- ⚠ **Suppressed under a picker overlay.** The option list is a modal that states its own
  affordance and covers only the middle of the panel, so a footer drawn under it survives as the
  pills that stick out either side — a half-eaten row describing a gesture that is not the one in
  progress. `enumOverlayWouldDraw()` is the shared predicate, called by both the overlay and the
  stand-down, so the two cannot drift.
- See §3.8 for the pill's own drawing rules and the BACK-reservation mechanism.

### 3.3.2 The footer rule

A 1px hairline across all 128 columns at `MV_RULE_Y` (56), drawn with the hint row and suppressed
with it under a picker overlay.

⚠⚠ **THIS IS A DAVEBOX DECISION, NOT A PORT, AND THE PORT WENT THE OTHER WAY.** Upstream *had* this
rule and **deleted** it (SCH-50 `no-rule`: *"THE RULE IS GONE"*); its `RULE_Y` survives only as the
top of the band the footer owns, not as a row anything draws. Our footer adoption matched upstream
exactly — the rule was never dropped, it was never there.

⭑ **Upstream's argument does not transfer, which is why asking for it here is right.** It rests on
*three* clear rows between the last label band and the pills. davebox's map is tighter: the label
band's own bottom row (55) plus row 56 is **two**, and the first of those disappears the moment a
knob is touched, because the inverted strip fills the whole band. At a touch there is exactly **one**
row between a solid white label strip and a row of solid white pills, and without a rule those read
as one block.

- ⚠ **Row 56 is the only row available.** 49–55 belongs to the label band (and is filled edge to
  edge when touched); 57–63 is the pill band, whose fill starts on its first row.
- ⚠⚠ **The latch frame's bottom edge lands on the same row**, so `drawKitLatchBox`'s dashed phase
  **knocks its gaps out** (writes 0) rather than merely skipping them. A dashed edge that only
  *adds* ink leaves the rule showing through every gap: the bottom edge reads solid in both phases
  and the latch's solid↔segmented animation dies on that edge with nothing to say so. Knocking out
  is also the file's existing idiom for a mark on filled ground, and it makes the frame correct over
  any ground rather than only over black.

### 3.4 The arc knob

`r = 8`, centred in the 20×16 widget box. Ported from param-pages' `drawArcKnob`.

```
track    230° start / 260° sweep   open at the bottom
pointer  225° start / 270° sweep   hub out to 0.68r
mod dot  r - 2                     the plus spans r-3 .. r-1
```

- ⭑⭑ **The track is an OPEN arc.** A full 360° ring under a pointer that only sweeps 270° leaves
  90° of track the value can never reach, and says the control **wraps** — which davebox's discrete
  kinds explicitly do not (§8 *clamp, never wrap*). The old closed ring was contradicting the input
  grammar. The track reuses the pointer's own numbers, so the two agree by construction.
- ⭑ **The pointer floats.** Welded centre-to-rim it reads as a clock hand or a pie slice; a short
  stroke aimed outward reads as an indicator against a scale.
- ⭑ **The 5° inset between pointer travel and track is deliberate.** At either extreme the pointer
  aims just *past* the end of the track, into the gap, so "fully closed" and "fully open" are
  visibly ends rather than the last position before one. The pointer bottoming out on the 225°
  diagonal also puts both extremes on a clean 45° run rather than a rounding-dependent angle.
- ⭑ **The gap is what makes r8 fit.** A closed ring at r8 needs 17 rows and the box is 16; the open
  arc's lowest pixel sits ~0.64r below centre, so the shape is 14 rows tall.
- ⚠ **The tip is 0.68r, not Movy's 0.85r.** At 0.85 the tip merges with the rim, and it runs
  straight through the band the modulation dot occupies. Both were upstream's reasons for moving.
- ⚠ **One angle function** (`knobAngleRad`) serves the pointer *and* the dot. Two copies is a knob
  whose dot sits where its own pointer cannot reach — and with an open track, an out-of-sweep dot
  floats in the gap, off the scale it is meant to be riding.
- ⚠ **A distance-rounded ring, not a midpoint walk and not disc-minus-disc.** The midpoint walk
  strands a lone pixel at each compass point (a spike); disc-minus-disc strands four detached dots.
  One pixel per row and one per column, unioned — a plain distance-rounded annulus is 1.41px wide at
  45° and blobs at the shoulders.
- ⚠ **No `draw_arc`, though this fork's host binds one.** `ui_movy.mjs` must load standalone in node
  for the previewer and the two offline renderers. A native path plus a JS stub is two rasterisers
  that must agree pixel for pixel, and upstream records that exactly this gap is how a visible
  circle defect survived review. One rasteriser; ~0.27ms for eight knobs at the measured 490ns per
  crossing, no worse than the walk it replaces.
- **The bipolar centre tick is davebox's own, adapted** — param-pages has no bipolar arc treatment,
  its arc takes a single 0..1. A bipolar value means *distance from centre*, so centre must look
  like centre. It lands better on the new geometry: travel is symmetric about 12 o'clock
  (225 + 0.5×270 = 360), so the tick marks the true midpoint rather than approximately it.
  ⚠ Length is **r/2**, not the old r/3.5 — that stub was measured against a midpoint-walked circle;
  on the distance-rounded ring it reads as local thickening and at r8 it was simply invisible.
  ⚠ ACCEPTED: at exactly centre the modulation dot lands on the tick. The two coinciding *is* the
  reading "the source is at centre", and there is no room outside a ring that already reaches the
  box's top edge.

### 3.5 The enum square

`MV_ENUM_W = 28` (a wider slot than the 20px widget box, centred in the same 32px cell),
`MV_ENUM_MIN_W = 15`, the 4×5 face, notched corners.

- ⭑⭑ **The width is the VALUE's, not the cell's.** The box sizes to the word it holds and is
  centred in its slot, so a shrinking box closes in from both sides rather than sliding off its
  own cell.
- ⭑ **This is what retired the `AUDI`/`O` wrap.** The old rule was a blind 4/4 character slice in a
  3px face. `enumSquareLines` asks **"does this need to break at all"** *before* any rule about
  where a break lands — running the placement rules unconditionally is how `POLY` became `POL`/`Y`
  and `I+II` became `I+`/`II`, both of which fit whole and neither of which reads as itself split.
  AUDIO measures 21px against a 24px interior and now fits on one line.
- ⭑ **A single line gets 3px of side margin, not 1**; two-line values are excluded, being at the
  cap already. The cap enforces the degradation on its own, so the margin fades 3px → 1px → none as
  the text grows and the widest values draw exactly as they would have.
- ⚠ **The margin survives every width, including mid-animation.** A bowl (O C G D) one pixel off
  the border touches it at a glance. Budget is `w-4` at whatever `w` currently is, measured per
  frame — which is also what makes a growing box safe.
- ⚠ **Centred in the interior (`w-2`), not the budget (`w-4`)** — centring in the budget puts every
  value two pixels left of centre, uniformly, which reads as a drawing mistake.
- ⚠ **The line COUNT is a function of the value alone**, measured against the full budget, never
  against the animating width — or a value that has not changed flickers between one and two lines
  mid-flight.
- **Animation (`MV_ENUM_ANIM_MS = 120`)**: only the FRAME travels; glyphs swap outright, there
  being no between-state for a letterform at this size. `anim`/`nowMs` are optional and trailing —
  **without them nothing moves**, which is what keeps every existing caller byte-identical.
- ACCEPTED COLLISION: the fader is also a notched framed box, so the two are distinguished by
  CONTENT rather than silhouette. Declined-alternative-and-kept upstream, not an oversight.
- ACCEPTED: a word longer than the interior still splits 3+3.

### 3.6 The opaque box — and the tri-state it exists to spell

For a value you cannot **turn**: a file, a path, a string. A framed box with a **chevron broken
into its right edge**, the value's head set in the 4×5 face.

| state | shows | means |
|---|---|---|
| a path | the basename, **set left** | truncated from the tail, so the start is the part worth showing |
| `''` | **NONE**, centred | nothing is chosen — a real reading about the module |
| `null`/absent | **--**, centred | the read has not answered — we do not know |

- ⭑⭑ **Both used to say `--`.** That is the tri-state collapsed in the place it is most visible: a
  sample slot with no file looked exactly like a sample slot whose name had not arrived yet. In
  `ui_cells.mjs` the bug was literally `rawValue ? … : '--'` — `''` is falsy.
- ⭑ **A placeholder is centred; a value is set left.** Set left, `NONE` sits hard against the frame
  with a gap to the chevron and reads as a value that failed to fill.
- ⚠ **NONE, not EMPTY** — the word that was asked for and does not fit: 23px against a 21px budget,
  rendering as `EMPT` with the chevron jammed against it.
- ⚠ **The chevron is NOT a "this opens" mark.** It is the *widget* for a cell with no value-shape
  to show. The door mark is the **corner brackets** (`opens: true`), drawn around the CELL after
  the widget so they read the same over a box, an arc, or a span graphic — every alternative tried
  attaches to a frame, and a divable param drawn as a waveform has not got one. They must stay
  inside the widget band or they merge into the label strip.

### 3.7 The trigger button

A raised physical button: cap, sides, base arc. **Idle** is an outline, **selected** fills the cap,
**fired** presses it down and radiates impact stubs.

- ⭑ The affordance has to be ON the control — a trigger has no value to read, so nothing else on
  the cell says it is pressable.
- ⚠⚠ **A BUTTON IS FOR FIRE-ACTIONS ONLY, and `scope: 'action'` is not that test.** Three params
  carry that scope and exactly one is a trigger:

  | param | what its cell holds | widget |
  |---|---|---|
  | **Lgto** | nothing — `fmtLgto()` returns `->` unconditionally, one-shot, `oneWay` | **button** |
  | **Strch** | the last turn DIRECTION (−1 / 0 / +1, reset to 0 at rest), read `/2` · `1x` · `x2` | `valsq` |
  | **Shift** (Nudge in alt) | an accumulating signed counter (`+= dir`), read `+0` · `-3` | `valsq` |

  The last two are signed **values**, and a pushbutton is the wrong picture for them (Josh: *"stretch
  and shift don't make sense as trigger button widgets bc they're bipolar"*). A button says "press me
  and something happens"; these say "here is where you have got to".
- ⚠ **They are bipolar but NOT `arcbip`.** An arc needs a **range** to point along, and these declare
  `min = max = 0` — the value is a running total the DSP owns, not a position on a scale. There is
  nothing to normalise against, so an arc would be inventing bounds. The signed big number shows the
  number and claims nothing about limits, which is what is true.
- The value is now **persistent**, where the old `< >` square revealed it only while the knob was
  held. That was the point of the old widget and it is what made these read as buttons.
- ⚠⚠ **The flash is display only.** `buttonPhase(fired, now, held)` is pure and resolves the state
  from timestamps the caller already has. Nothing here fires anything, and **no knob-turn trigger
  path was added**; what makes the flash happen is the existing click, unchanged.
- ⚠ **A press does not clear the bursts already travelling** (`BTN_FLASH_MS = 300`,
  `BTN_PRESS_MS = 120`). Overwriting a single timestamp made a rapid second press swallow the first
  ring and restart from the centre — an animation glitch rather than two events.
- ⚠ The fill and the outline are **both** drawn on a highlighted cap, in that order: filling alone
  left the rim a pixel short at the shallow top and bottom.

### 3.7.1 The note roll

`drawKitNoteRoll(x, y, w, h, notes, spanTicks, { rows, win, barTicks, playhead })` — a part in
miniature (Import MIDI's parts list and options page). One row per pitch (or per pad), bottom up;
a ruler under it ticks each bar, taller every fourth, thinned to every fourth when bars crowd.

- `win` is **what will land**: bracketed, and every note whose onset falls outside it is **dotted**.
  Dotted is the §3.1 idea on a single row — the thing exists, it will not arrive.
- A note is at least **2px** wide (3px when dotted, so the gap in `x.x` is visible): a 1px hit is
  indistinguishable from noise at this scale.
- Pure: descriptor in, pixels out. `tools/preview_midi_import.mjs` renders it in place.

### 3.8 The footer hint row

`drawKitHintRow(y, hints)` — `[key, action]` pairs, most important first. The KEY is inverted into
a notched pill and the ACTION is plain beside it, so the pair reads as one thing; without the pill
a row of hints is an unparseable run, *"JOG PAGE CLK MENU BACK EXIT"*.

- ⭑⭑ **BACK's room is reserved BEFORE anything else is laid out**, so on a narrow row the MIDDLE
  hints lose the fight. A naive left-to-right loop drops whatever does not fit — which is the last
  hint, and the last hint is BACK. A footer that silently drops the one hint telling you how to
  leave is worse than a footer with three hints on it.
- **The canon** (`MV_FOOTER_CANON`): keys are `JOG · CLK · BACK · SHFT · MUTE · KNB`, fixed by the
  hardware. Actions are free **except after BACK**, where the word says *where back goes* —
  `EXIT` leaves the view entirely, `OUT` rises one level within it. Keeping both is deliberate:
  collapsing them would say "back" does one thing when it does two, and that is the one thing the
  user cannot see before pressing it.
- ⚠ All four corners notched, bottom pair included — the panel is inset in plastic, so the ground a
  bottom corner reads against is the bezel.
- **No rule above it.** Three clear rows and a row of inverted pills is already unmistakably a
  different kind of thing.
- ⚠ **This does NOT replace `_perfChip`.** They are different objects: a perf chip is a *mode
  indicator* (one word, filled when on), a hint is a *key pair*. Measured: `HOLD` is 27px × 9 rows
  as a chip and 21px × 7 as a hint pill. The perf chips are left alone; this is the drawer every
  new hint row uses.

### 3.3 ⭑⭑ Two states: PILL or BOX, and it is a rule, not a taste

> A two-state cell takes the **switch pill** when **both** of its state names are in the boolean
> vocabulary — `off on no yes 0 1 false true disabled enabled`, case-insensitive. Otherwise it takes
> the **enum box**, the same framed micro-font square a five-option enum takes.

`isBooleanPair()` in `ui_cells.mjs` is the one implementation, ported verbatim from upstream's
`BOOL_OPTION` so the two surfaces cannot drift to different ideas of what a boolean is. Every
two-state cell in the tree goes through it — the data-driven path (`toRenderCell`'s `tog`,
`kitCellForKnob`'s `fmtBool`) and the hand-written ones (`toggleCell()` in `ui_render.mjs`) alike.
There is no per-cell `kind` for an author to get right, deliberately: **the cell that gets it wrong
is invisible** — a pill on a word pair still draws, still toggles, and just stops saying which word.

- **Why the pill for a boolean.** It says its state with AREA: track filled versus track empty, slug
  knocked out versus slug in ink. Legible across the room, and completely dumb — it carries "which
  of two" and nothing else, which is all a boolean has.
- **Why the box for words.** The word IS the information. This is the half of the split that fixes
  something rather than restyling it: the two-state bar these cells used to take showed a fill
  LEVEL, so Step/Audio, Mono/Poly and LP/HP all drew as "full" or "empty" and the word appeared only
  while the knob was held. That is upstream's *"widget that tells you nothing"* exactly.
- ⚠ **Half a pair is not a boolean.** `Off`/`Lock` is a toggle whose ON state is NAMED, and naming
  it was a choice; it takes the box and keeps its name. Spell it `On` and it becomes a pill on its
  own — that is the rule working, not a bug.
- ⚠ **A pill must never animate.** Upstream removed both a 120ms slug slide and a 160ms fill after a
  device report of "distracting": a switch is the control you flip most often and least
  deliberately, and no calibration of a duration fixes a thing that should not be moving. Nothing is
  lost — the two states already differ by most of the widget's area, so a flip is the loudest
  possible change even between two frames.
- ⚠ **The 2px slug inset is the floor, not a preference.** At 1px the slug is 8-connected to the
  wall on its own row and the two merge: OFF stops reading as "a block parked at one end of a track"
  and starts reading as "the left half of this box is thick" — the same picture at both seats, and
  therefore no switch at all.
- ACCEPTED COST: ON is a dark cell, so a page with several switches on is a row of black blocks.
- ACCEPTED COST: a word longer than the square splits 4/4 (`AUDIO` → `AUDI`/`O`). That is `sqLines`'
  existing rule for every named enum on the device, not something the split introduced; changing it
  would move every enum square at once.

**The fader** (`vbar`) is adopted at the **dispatch**, not by renaming the kind at each call site:
the descriptor still says "this is a level, bottom-up", which is the caller's business, and what
that looks like is `ui_movy`'s. That is the property Rule 0 exists for. Its argument over the plain
bar is that the interior lattice re-phases on a sub-row remainder, so a detent too small to move the
boundary still moves the texture — upstream measured 44 distinct pictures per 127 steps against the
plain bar's 12. ⚠ This knowingly breaks the absolute-coordinate rule the fills follow; here the
re-phasing IS the signal, and a rail plus a gap between adjacent cells leaves no seam for the
mismatch to show at. `drawVBar` stays exported as the honest plain bar; nothing on a cell grid
uses it.

## 4. Header and page bar

⭐⭐ **THERE ARE TWO HEADERS, AND THE SURFACE DOES NOT CHOOSE — ITS LAYOUT DOES** (Josh,
2026-08-31: *"i want module editor ui to be 1:1 with param pages ui to the extent that there
aren't any conflicts"*). `KIT_LAYOUTS` in `ui_movy.mjs` declares a row map **and** a header style
together, and `kitUseLayout()` selects both at once. They are one decision because the row map
**depends** on the header: a filled band needs a dark row under it before a white bar segment can
be seen against it, and a plain band does not. Pinned by `tests/host/test_kit_layout_split.sh`.

| | **BANK** — track-view bank cards | **SOUND** — module param pages |
|---|---|---|
| header | `filled` — `drawKitHeader` | `split` — `drawKitHeaderParamPages` |
| page bar | none (deliberate, below) | row 7, flush under the band |
| grid | rows 9-23 / 32-46 | rows 9-23 / 33-47 (= param-pages) |
| widget box `MV_KW` | 20 | 17 (= param-pages) |

### 4.1 The FILLED header — bank cards

- **Resting** (`drawKitHeader`): filled white bar, **black** text, left-aligned at (2,1),
  ALL CAPS. The `invert` flag gives the secondary-bank variant (white-on-black). ⚠ These colours
  are inverted relative to canvaskit v27 — davebox's flavour, Josh's call.
- **Touched** (`drawKitTouchedHeader`): the bar drops out and the **full param name**
  renders centred in white, with a 1px rule at `MV_BAR_Y`. The state flip *is* the touch feedback.
  The label strip below simultaneously swaps from name to **value** — movy's signature swap.
- **No page bar, ever.** Tried three ways in one sitting (segments under the band, segments with a
  separator row, notches cut into the band) and ended by Josh: *"let's just get rid of the
  indicator row altogether."* The jog opens a **named** bank picker, so the card already says which
  bank you are on in words. Do not re-add without him asking.
- **Status glyph**: a down-chevron top-right (`drawKitAltArrow`) means "this bank has alt params".
  It may itself blink. This is the whole glyph vocabulary — resist adding more.

### 4.2 The SPLIT header — sound mode's module editor (param-pages, 1:1)

⭐ **Normative for sound mode since 2026-08-31.** `drawKitHeaderParamPages(left, right, inverted)`
was a dormant mockup drawn only so `tools/render_widgets.mjs` could put upstream's header beside
ours for the decision. The decision went to upstream's.

- **Resting**: a **plain** (uninverted) ground carrying the **module** left and the **page** right,
  both font4x5, 5-row glyphs at y=1 in a 7-row band. The split is **measured**: the right side is
  fitted into 60% of the width first, and only re-fitted if that would push the left below
  `MV_HDR_MIN_LEFT` (55%). A fixed 55/60 split sums to 115% and draws the two sides through each
  other. ⭑ This screen previously showed the page name alone and never named its module.
- **Touched**: the band **fills** and the glyphs knock out of it, carrying the param's **full name**
  left and its **value** right. That is upstream's whole reason for having room on this band, and
  it is what makes an abbreviated cell label affordable. The label strip below still swaps to the
  value as well — so touched says the value twice, once in full and once under the knob. Upstream
  does exactly that.
- ⚠ **Both clear rows in the band are load-bearing.** Inverted, a glyph flush to either edge runs
  its ink into the boundary and the highlight bleeds into the border.
- ⚠ **No rule underneath.** Row `MV_HDR_H` belongs to the page bar; a single-page module simply has
  two clear rows before the grid.
- **Page bar** (`drawKitPageBar`, row 7, drawn in **both** states): one segment per page, the
  current one **double height** — not blinking; a blink is unreadable in half its cycle and costs a
  redraw cadence. Separators carry **section** structure: pages of one section sit flush, a 1px gap
  marks the next, so the bar reads as a map of the module. The remainder is spread across segments,
  never into gaps. `count <= 1` draws nothing.

### 4.3 What is deliberately NOT 1:1

- 🔴 **Knob feel and gesture latches.** No knob-engine port, no 2-way flip, no trigger latch. Josh
  unified the feel on 2026-08-26 (`6ff275a0`); `test_knob_curve_matches_host.sh` pins it. This is
  the exception most likely to be broken by reading "1:1" literally.
- 🔴 **Peek decay.** Upstream's 700 ms decay exists because their grid has no touch sensor;
  davebox's touch-held list is strictly better. Primitive built and dormant.
- 🔴 **Variable-length chains.** param-pages' editor assumes a chain that grows; we are pinned at
  `MOVE_FX_BLOCKS=4` + fx3/fx4, so the **knob card is unported**. Structural — a true 1:1 needs the
  FX-parity work, deferred on the board.

**HUD card** (P7): `hudCard(title, value)` in `ui_movy.mjs` is the reusable value-HUD frame —
near-full-width card, header-font title left / value right over a rule, returns the body rect for
the caller to fill (waveform, meter, custom read-out). New value-HUD work composes on it.
`drawKitValueOverlay` (the turn-to-reveal zoom) keeps its own zoom-box lifecycle; it predates the
card and stays.

**Host header matches (P7).** The host's `drawMenuHeader` draws the same filled-bar/black-text
treatment, so host-native screens (Tools, Global Settings, Master FX, pickers) read as the same
app. Its bar's bottom edge replaced the old separate rule line.

## 5. Lists, pickers, dialogs

### 5.0 ⭑⭑ WHICH CHASSIS — the rule, and why it exists

Two list chassis are documented below and both are legitimate, which for months
left no answer to *which one do I reach for*. The answer was therefore whichever
file a screen happened to be written in: `ui_sound.mjs` was 37 kit calls and 0
host, `ui_dialogs.mjs` was 0 kit and 31 host. Nobody chose that.

**The rule, normative as of 2026-08-15:**

> **A screen that lists the app's own structure renders on the KIT**
> (`drawKitHeader` + `drawKitList`). **The host chassis is for DIALOGS** — a
> header, some prose, and a button row.

Corollaries, each of which was a real screen before the cohesion pass:

- **⚠ SUPERSEDED 2026-08-27 — the ROW FONT is no longer a per-row choice.**
  The menu type rule (Josh: *"Header is always HDRfont. Listings under header are
  always schwung stock. params, anything else to the right are always movy
  small."*) made the stock font `drawKitList`'s DEFAULT for every label, so
  `hdr: true` **no longer selects a label font at all** — it steers only the
  centred `note` rows. The two PICKERS opt out by name (`hostLabels: false`),
  which is the only path that still reaches the header-font branch.
  *(What this bullet used to say: `hdr: true` gives a row the header font, use it
  for the app's own rows and leave it off for names out of data. That advice
  became a no-op the day the default changed; it is kept here because a row that
  still passes `hdr: true` is not wrong, merely inert.)*
- **A confirm or an info screen stays a dialog.** It already shares the filled-bar
  header and the one button family (§5), so it reads as the same app. Converting
  it to a list is churn that looks like progress.
- **Do not hand-roll a list.** Every hand-rolled one in this tree drifted: its
  own row height, its own inset highlight, its own scroll glyphs, and a guessed
  truncation. All are gone; do not add the next one.
- **Do not invent a selection idiom.** Inverse video is it. A `< NAME >` value
  row and a `[x]` checkbox both existed here; the second actively collided with
  §6, where square brackets mean *being edited*.
- **A row's end says what a click does** (Josh, 2026-12-03). A row that ASKS
  before it acts — a Yes/No, the keyboard, a length, a picker of what to use —
  ends its label in `...` (`Quit...`, `Rename...`, `Swap Module...`). A row that
  OPENS another list or screen without asking shows a chevron (`Projects >`,
  `Presets >`). A row that acts at once carries neither (`Merge next`,
  `Export to MIDI`). A row that asks only sometimes (a region's Delete asks
  only when a region follows) carries neither. Three dots, never the `…`
  character.
- **A row that holds a value shows the value.** `chevron` and `value` are
  mutually exclusive by construction, so the right-hand column always answers
  exactly one question. A row that opens an overlay AND has a value to show (an
  enum param, a knob's assignment) keeps the value — the chevron is for doors
  with nothing else to say.
- **⭑ QUALIFY ON COLLISION ONLY** (Josh, 2026-08-27). A list of things named by
  DATA shows the bare name; a qualifier is added to a row **only when another row
  in the same list carries the same name**, and it is a `qual` (movy small, beside
  the name), never folded into the name itself. The knob/LFO target lists read
  `Synth: Noisemaker` for months, which made them read as something other than
  "pick the module" — but the prefix was silently doing disambiguation work,
  because the same module can be loaded in two FX slots. Count the names; qualify
  the duplicates; leave the rest alone.


- **Menu list** — `drawMenuList` (`src/shared/menu_layout.mjs`). Host font, `LIST_TOP_Y = 15`,
  `LIST_LINE_HEIGHT = 9`, labels at `LIST_LABEL_X = 4`, values right-aligned from
  `LIST_VALUE_X = 92`. Selected row is inverse video with a `"> "` prefix (unselected: two
  spaces). Edit mode wraps the value in `[brackets]` and shifts it left to compensate. Long
  selected labels marquee. Scroll arrows top/bottom.
- **Picker overlay** — `drawKitEnumOverlay` → `drawKitListOverlay`. Inverse-video selection,
  right-edge scrollbar track + thumb when the list overflows. The same component serves named
  enums *and* short numeric ranges: a `count`/`oct` cell synthesizes an option list so browsing
  feels identical.
  ⚠ **It is no longer a fixed 64×48 box** (changed 2026-08-25/27): the box **auto-sizes its width
  to its longest label** and only ever GROWS from the zoom footprint, so a short enum still shares
  its outline with the value zoom while `SOUND + CONFIG` is not cut to `SOUND +`. `maxW` caps it,
  `tall` grows it downward for the selection overlays. Rows are the **stock** font by default;
  `hdrFont` is the BANK picker alone, which previews bank names and so must match the header font
  it is about to land on.
  ⚠ **5 rows is the ceiling** for a tall box and the gain is all at the bottom: a 6th needs a top
  edge at y ≤ 6, inside the header band.
- **Stacked list** — `drawKitStackedList(depth, rows, sel, opts)`: the 108-px box (x 10 at
  depth 1) a menu floats in over a dimmed screen. `topY` / `bottomY` place the box. `font: '4x5'`
  draws the rows in the BANK-HEADER face instead (uppercase, `rowH` 7 from 2 px inside the frame,
  inverted selection band, value right-aligned, a 1-px scroll thumb with no rail, the cursor pinned
  to the bottom row once it would leave the window) — a short pop-up that leaves the rest of the
  screen to something else: the AUTOMATION lane ops (box rows 3..33, four rows) over the lane's
  graph. Callers that pass no `font` are unchanged to the pixel.
- **Page bar** — `drawPositionBarGeom` (`ui_render.mjs`): rows 50–53 across x 4..123 by default;
  `barY` / `spanX` / `spanW` move it (the lane graph's bottom edge: row 60, x 1..126, the curve's
  own span), and a FRACTIONAL `playStep` moves the dot by tick.
- **Section picker** — `drawKitSectionPicker`, full-screen, one row per section, same selection
  and scrollbar grammar.
- **Scrollbar** — right-edge rail + a solid 2px thumb, **no arrows**. The rail is the extent of the
  list and the thumb is where you are in it; an arrow says "there is more" a second time and reflows
  the row it sits on as it appears and disappears. The rail is **dotted** and the thumb is solid — drawing
  both solid makes the thumb a thicker piece of the same object, so the eye has to measure widths to
  read a position. Default for every `drawKitList` list since 2026-08-29; `dottedRail: false`
  restores the solid rail and nothing passes it. ⚠ A list that fits draws no rail at all; the flag
  is inert there, and a rail with nothing to say is worse than none. ⚠ `drawKitListOverlay` draws
  its own rail and is still SOLID — a deliberate remaining inconsistency, not an oversight; it is a
  one-line change whenever the picker is looked at.
- **Dialogs** — buttons are **No left, Yes right**; selected is filled with black label,
  unselected is outlined with white label; `Back` = No, `Jog` = Yes.
- **Text entry** — the kit does not draw a keyboard and neither should we. Open the host's
  (`src/shared/text_entry.mjs`).

✅ **One dialog implementation (P7).** The normative button primitive lives in
`src/shared/menu_layout.mjs` (`drawDialogButton` / `drawDialogYesNoRow` / `drawDialogOkButton`);
`ui_dialogs.mjs` delegates to it, `drawConfirmModal` renders the side-by-side row, and the
message/confirm overlays use the shared button. New dialogs route through these — never hand-draw
a button.

- **Shared movy list** — `drawKitList` (`ui_movy.mjs`, P7). The one full-screen list body for
  movy-chassis screens: label font, one row height (10px default), windowed scroll with the
  right-edge scrollbar, inverse-video selection, optional right-aligned value / `>` chevron /
  header-font rows, and the same `[brackets]` edit grammar as `drawMenuList`. All of sound
  mode's lists and the knob/LFO editors render through it — and, since 2026-08-15, Global
  settings, the project screens, the snapshot picker and the clear-automation menu.
  Row kinds beyond a plain label:
  | key | draws |
  |---|---|
  | `hdr: true` | the row in the HEADER font (see §5.0) |
  | `value` | right-aligned, always the label font |
  | `qual: '…'` | a small qualifier drawn just AFTER the label, in the movy font, subtracted from the label's own width. For a disambiguator that belongs to the NAME rather than to the right-hand column — a module row is `NAME  fx1  >`, so the right edge is already spent on the chevron. ⚠ Use it only where the qualifier carries information (see §5.0's *qualify on collision only*) |
  | `mark: '…'` | a short tag in a left GUTTER before the label, as wide as the widest mark in the list, so every name starts at the same x — the SnapMorph list's pick order `[1]`. `mark: ''` is an unmarked row that still aligns. ⚠ Never a prefix in the label padded with spaces: the label fonts are proportional, so that never lines up |
  | `chevron: true` | a `>` in the value position — a door |
  | `editing: true` | wraps the value in `[brackets]`. ⚠ Only if the caller is not already bracketing it: `formatItemValue` does, and both together render `[[MINOR]]` |
  | `divider: true` | a rule on its own row. ⚠ Costs a whole row — worth it on a ~15-row screen, not on a 3-row one |
  | `note: '…'` | a **centred, non-selectable status line** at full row height. 1-bit has no dim, so "information, not a control" is said by centring and by the cursor stepping over it (§6). Full height because these REPLACE an action row and a shorter one would reflow the menu under the user's thumb |
  ⚠ `sel < 0` means **nothing on this screen is selectable** — a prompt whose only
  inputs are a pad or Back. Without it the clamp highlights row 0, which reads as
  a selection on a screen that has none.
  ⚠ Callers must make `divider` and `note` rows unselectable themselves; the list
  draws them but does not own the cursor.

## 6. Selection, focus, editing, disabled

| State | Rendering |
|---|---|
| Selected (list / overlay row) | Inverse video: `fill_rect(…,1)` + text in `0` |
| Selected (list, additionally) | `"> "` prefix; unselected rows get `"  "` |
| Touched (grid cell) | Label strip inverts **and** swaps name → value; header shows full name |
| Editing (list row) | Value wrapped in `[brackets]` |
| Selected (dialog button) | Filled box, black label; unselected = outlined box, white label |
| **Disabled** | **No visual state.** 1-bit has no dim. Render the *value* as `-` (`fmtNA()`) |

That last row is normative and worth stating plainly: on this display "greyed out" is not
available, so unavailability is communicated in the value, not the styling.

## 7. LED grammar

Track identity is the organizing axis; everything else is a modifier on it.

**A lit button promises that pressing it does something HERE.** A screen that owns the surface
lights only the controls that act on it, and everything else is dark — Josh, 2026-09-22, on the
project picker: *"we need all buttons led's OFF except those that function in that mode."* Such a
screen is ONE painter that replaces the view painters, never a painter that runs after them and
overwrites: an overwrite through the cache loses to any painter writing uncached every tick (the
picker kept the session view's red scene-row steps lit that way). Worked example:
`paintProjectPickerSurface` in `davebox/ui/ui_leds.mjs`.

```js
TRACK_COLORS     = [Red, Blue, BrightGreen, Green, BrightPink, RoyalBlue, Mustard, DeepGreen]
TRACK_DIM_COLORS = [66,  DarkBlue, DarkOlive, 86,   DeepWine,   96,        70,      86]
LED_OFF = 0            LED_STEP_ACTIVE = 36        LED_STEP_CURSOR = 127
CC_SCRATCH_PALETTE_BASE = 51   /* 51-58: per-knob value brightness */
OOB_SCRATCH_PALETTE     = 50   /* 50% white — out-of-bounds steps  */
BEAT_MARKER_PALETTE     = 49   /* 10% white — beat markers         */
CC_GRADIENT_BASE        = 59   /* 59-61, 3 levels                  */
CC_GRADIENT_SCALARS     = [0.30, 0.60, 1.0]
```

| Meaning | Colour |
|---|---|
| Track identity, active | `TRACK_COLORS[t]` |
| Track identity, idle | `TRACK_DIM_COLORS[t]` |
| Playhead on a step | `TRACK_COLORS[t]` solid |
| Queued / will-relaunch / pending stop | Blink `TRACK_COLORS[t]` ↔ `TRACK_DIM_COLORS[t]` |
| Selected / sounding / active thing | `White` |
| Muted | `DarkGrey`, no flash |
| Armed for record | `Red`, or red-intensity scratch `(v,0,0)` |
| Playing with a live CC value | Green-intensity scratch `(0,v,0)` |
| **Copy source** | Blink `White` ↔ `LED_OFF`, 24-tick — identical for steps, drum lanes, clips |
| **Rec under a keyboard** (dictation) | dim `16` available · dark while the transport runs (refused) · solid `Red` listening · `White` pulse transcribing — `dictationRecLed()`, painted by the transport chain and the picker's surface painter |

⚠ **Only three white brightness levels are usable** (`CC_GRADIENT_SCALARS` = 0.30 / 0.60 / 1.0).
The LEDs cannot resolve a finer ramp; a smooth gradient will read as noise.

### 7.1 Knob indicator rings (CC 71–78)

`ui_knob_leds.mjs` — pure, no state, no sends; `ui_leds.mjs` keeps the caching and the writes. On a
param bank the rings ride the VALUE:

| | |
|---|---|
| Knobs 1–4 | white ramp — `DarkGrey2 · DarkGrey3 · LightGrey · OffWhite · White` |
| Knobs 5–8 | amber ramp — `DarkBrown · BurntSienna · Tan · BrightOrange` |
| Unbound / unread | **colour 0**, and nothing else |

- **The grid draws 8 params as two rows of four; the hardware is one row of eight.** Nothing on the
  device says which encoder drives which drawn cell — the hue does.
- ⚠ **The floor is not zero.** A bound knob stays lit however low its value, because the row identity
  has to survive a parameter sitting at its minimum. Colour 0 is RESERVED for "nothing is bound
  here": a dark ring is a ring that will do nothing if you turn it, and lighting an unread key at
  the bottom of its ramp is a confident lie about where the value sits.
- ⚠⚠ **The ramps are ordered by LUMINANCE, which is not the same as by name.** Upstream's first cut
  picked amber constants by what they were called and got `#250E05 → #876700 → #491804 → #C93C00` —
  the third step is DARKER than the second, so a sweep went dim, bright, dark, bright. Reported from
  the device as "the LEDs work but the curve is off". A ramp is ONE hue's dark → dim → full; verify
  a change against the hex in `constants.mjs`, never against the name.
- ⚠ **The step thresholds are derived from the ramp, not written beside it.** Hard-coded thirds
  against a 3-entry ramp silently left the last entries of a longer one unreachable.
- ⚠ **CC 71–78 and nothing else.** The same CC carries encoder rotation IN and the ring colour OUT.
  Notes 0–9 are the capacitive touch sensors, input only.
- There is **no "restore on leaving the bank"** to write: the LED pass recomputes all eight rings
  every frame from whatever bank is active, so leaving a param bank repaints them by construction.
  The shim-side `shadow_restore_knob_leds` edge is for the other direction — handing the surface
  back to Move — and davebox owns the surface for its whole lifetime.

*(This replaced a binary white-if-changed-from-default rule, which lit a freshly-opened bank at zero
knobs and could never say where anything sat.)*

Batch LED writes: `LEDS_PER_FRAME = 8`. The output buffer holds ~64 packets and more than ~60 in
one frame overflows.

## 8. Input grammar

CC 3 jog click · CC 14 jog turn · CC 49 shift · CC 50 menu · CC 51 back · CC 71–78 knobs ·
notes 0–9 knob capacitive touch · pads notes 68–99.

**On a keyboard, Rec (CC 86) is push-to-talk:** hold to talk, release to transcribe (`src/shared/dictation.mjs`). It is handled ahead of the pads and the preview screen; while the card is up (listening, transcribing, or its notice) the keys under it are dead — no typing, no OK — and the keyboard takes nothing but Rec and Back. Back cancels the dictation (or takes a notice down), not the keyboard. While a dictation is live, or its notice shows, an **inset card** sits over the keyboard (`drawDictationCard`): listening = a mic, `LISTENING`, the seconds, a meter of the mic's level (the sampler's own peak, -48..0 dBFS) and a bar of the take against its 30 s cap (the same for every keyboard); transcribing = `TRANSCRIBING` with moving dots; a notice is centred in the same card. The title row keeps the name in view above it, stopping short of the sampler's recording dot at (123,1).

**Touch orients, turn reveals, release commits.** A bare orienting touch must NOT open the picker
overlay — only an actual turn does. This is the canonical grammar for every knob-driven overlay.

🚫 **The PEEK is VETOED and stays unwired** (Josh, 2026-08-29). It is the offered variant, and it is off. Upstream's knob grid raises an enum's option
list on the turn and decays it after `MV_ENUM_PEEK_MS` (700ms) because it has no touch sensor to
release. davebox does, so its list already stays up exactly as long as the finger does, and adopting
the decay would *remove* a display that works — what it buys instead is uncovering the three
neighbouring cells while you keep turning. `enumPeekExpired(turnedAtMs, nowMs)` is pure (the timer
lives in the caller, this file reads no clock) and `drawKitBankPage`'s `peekExpired` consumes it;
no davebox caller passes either. ⚠ A never-turned knob has NOT expired — `Number(null)` is 0, which
against any real clock is long past, and a caller that had not yet recorded a turn would suppress
the list for ever.

**Three response classes**, by how much travel a change should cost (values identical to
canvaskit's, defined in `davebox/ui/ui_discover.mjs`):

| Class | Kinds | Detents/step |
|---|---|---|
| Continuous | `uni` `bip` `fader` | 2 |
| Pick | `enumc` (>2 opts), `len`, `dir`, `oct`, `count` | 6 |
| Deliberate | `tog`, `enumc` (2 opts), `action` | 12 |

Rule of thumb for a new cell: **≤16 discrete values is pick, not continuous.**

**Discrete kinds clamp, never wrap** (`clampValue`). Wrapping turns an overshoot into a jump
across the entire range, which feels like a malfunction.

### Traps

- ⚠ **Every button delivers two edges** — down (`d2 === 127`) then up (`d2 === 0`). A hold gesture
  needs the up edge to know it ended. Handle Back centrally, before any press-based catch-all, or
  it double-fires (cancel on press *and* tap on release).
- ⚠ **The host steals jog-click (CC 3) and Back (CC 51)** to close a canvas. Opt out via
  `CONFIG.claims.jogClick` when drill-down navigation is needed.
- ⚠ **Undo (56) / Copy (60) / Delete (119) must be claimed** (`claims.editCcs`). Forgetting the
  declaration is the worst failure available: the gesture silently does nothing *and* the button
  still reaches Move, so a Copy or Delete acts on the user's real set behind the screen. Nothing
  errors, on device or at build time.
- ⚠ **Shift is CC 49, but is not forwarded in chain-edit** — poll `shadow_get_shift_held()`; CC 49
  remains the off-device fallback.
- ⚠ **Never derive a pad index from `note - 68`.** Pad rows run bottom-to-top:
  68–75 · 76–83 · 84–91 · 92–99.

## 9. Where the code stands

Honest status, so nobody mistakes the spec for the state of the tree.

| Surface | Shape |
|---|---|
| `ui_movy.mjs` + `ui_cells.mjs` | ✅ The reference. Pure, centralized, previewable off-device |
| `src/shared/menu_layout*.mjs` | ✅ Centralized; owns the one dialog-button family (P7) |
| `ui_dialogs.mjs` | ✅ Delegates buttons to `menu_layout`; every LIST on the kit since 2026-08-15 (Global settings, project screens, snapshot picker, clear-automation). Confirms and info screens stay on the dialog chassis by §5.0 |
| `ui_render.mjs` | ✅ Grid/header chrome all movy-composed; the remaining direct drawing is the signature sequencer visuals (session overview, track rows, position bars, perf mode) — deliberately bespoke, ruled out of the polish pass |
| `ui_sound.mjs` | ✅ All lists on `drawKitList`; confirms on the shared button row (P7) |
| `ui_knob_leds.mjs` | ✅ The knob-ring rule, pure and testable — §7.1. First slice off the 🟡 below |
| `ui_fonts_pp.mjs` | ✅ The three ported glyph tables. Pure data, no device imports |
| `ui_anim.mjs` | ✅ The animation store. Time in, never read — §0 |
| `ui_leds.mjs` / `ui_scene.mjs` | 🟡 Direct LED writes; the knob rings now delegate, the rest is still shared constants and no shared helpers |

**Two font systems are in simultaneous use** — the movy fonts and the host's built-in `print()` —
because the movy grid and the dialog body are genuinely different jobs. That is tolerable and now
visually reconciled: both share the filled-bar header and the dialog buttons, and §5.0 says which
one a new screen takes. ⭑ The mcufont 5×5 is no longer used for any header; Global settings was
its last such caller and moved to `drawKitHeader` on 2026-08-15.

**Upstream param-pages parity (2026-08-29, PIXELS ON / BEHAVIOUR OFF):** ported and **adopted** —
the arc geometry (§3.4), the switch pill / enum box split (§3.3), the fader column (§3.3), the
ghost fill on by default (§3.1), the dotted scrollbar rail on lists *and* overlays (§5), the
knob-ring ramp (§7.1), the enum square (§3.5), the opaque box tri-state (§3.6), the trigger button
(§3.7), the footer hint row (§3.8) — now ON every knob-bank page (§3.3.1), which re-cut the vertical map
(§3) — the waveform morph, and the big-number face (§2). Ported and **dormant until a
caller opts in** — the modulation dot and the label `~` (§3.2, no davebox cell has a modulation
source), the EQ curve and the sample track (§3, declared spans nothing declares yet). Ported and
**vetoed** — the enum-peek decay (§8, Josh: leave it unwired). **No knob feel, no gesture latch and
no input path was touched**: `ui_discover.mjs` is untouched, and everything above is either a
descriptor field, a viz flag or a widget swap. `tools/render_widgets.mjs` renders a before/after
pair for each. Not ported: upstream's header/footer identity, its big-number face (font licence
unverified — davebox keeps its 13pt), its page planner and its viz DETECTOR.

**Canvaskit parity (P7):** `drawVBar` (a `fader` cell renders as the vertical bar, no longer
falling through to `arc`), `hudCard`, and live waveform rendering (`shapeSample`, `drawWaveBox`,
`drawLfoWave` — the LFO editor's preview strip) are all ported. The ADSR span widgets were
already present.

## Related

`docs/API.md` (display and LED calls) · `docs/MODULES.md` (`ui_hierarchy`, canvas contract) ·
`davebox/docs/reference/LED_COLOR_REFERENCE.md` (the full per-screen LED tables) ·
`schwung-canvaskit/README.md` (the kit this language descends from).
