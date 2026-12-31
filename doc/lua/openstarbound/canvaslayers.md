# Canvas layers (retained overlays)

`CanvasWidget` userdata (from `widget.bindCanvas` or `interface.bindCanvas`) has retained overlay layers. A layer is a cell grid with a palette, checkerboard patterns and 1–4 px borders, pixel circles, pixel lines, moving dots, sprites and boxed labels. You send it once. The engine rasterises it in C++ into a nearest-filtered texture in native interface pixels and draws it every frame. You do not re-issue thousands of `drawRect` calls each frame.

- Layers **survive `canvas:clear()`**. Each layer is drawn below (`z = "under"`) or above (`z = "over"`) the immediate `draw*` calls of the frame. Layers with the same `z` are drawn in creation order; replacing a layer keeps its place. `canvas:drawLayer(name)` draws a layer between two immediate calls instead (below).
- Panning (`origin` / `offset`) only moves the texture. Only a **scale** change re-rasterises the layer.
- All pixel art is drawn in interface px and scaled by the interface scale (1–4), so at scale 3 every layer pixel is a sharp 3×3 square. With `ignoreInterfaceScale` the layer pixels are screen pixels.
- Feature detection: `if canvas.setLayer then ... else <Lua fallback> end`.

---

#### `void` canvas:setLayer(`String` name, `Json` spec)

Creates or replaces the layer `name`. A replaced layer keeps its transform and visibility unless `spec.transform` is given. Any schema or limit violation raises a Lua error that names the layer and the limit. Nothing is clipped silently. A failed call leaves the previous layer untouched.

#### `void` canvas:drawLayer(`String` name)

Puts the layer into the immediate draw list at the point of the call, like any other `draw*` call. Use it when the layer belongs between two things the script draws, for example a background that must not tint the territory:

```lua
canvas:clear()
canvas:drawImage(nebula, {0, 0})   -- background
canvas:drawLayer("territory")      -- retained layer, on top of the background
for _, s in ipairs(stars) do       -- stars on top of the territory
  canvas:drawImage(s.image, s.pos)
end
```

Rules:

- A layer named by `drawLayer` is drawn **only** there: it is skipped at its `z` position. This holds for as long as the call is in the draw list, i.e. until the next `canvas:clear()`. After a `clear()` without `drawLayer`, the layer is back at its `z` position.
- Calling `drawLayer` twice for the same layer draws it twice.
- A hidden layer (`setLayerVisible(name, false)`) is not drawn by `drawLayer` either.
- An unknown name raises a Lua error at the call. A layer removed after the call is simply not drawn.
- The call stores only the name. It allocates nothing per frame for names up to 15 bytes, and the layer costs the same as at its `z` position. `layerStats(name).drawMicros` includes layers drawn this way.

Feature detection: `if canvas.drawLayer then ... end`. Without it, keep the layer at `z = "under"` and draw the background into the layer, or accept the tint.

#### `void` canvas:setLayerTransform(`String` name, `Json` transform)

`transform = { origin = {ux, uy}, scale = pxPerUnit, offset = {x, y} }`. Keys you leave out keep their current values; the defaults are origin `{0, 0}`, scale `1` and offset `{0, 0}`. A layer point `u` lands on canvas px

```
px = round(u * scale) + round(offset - origin * scale)
```

so `origin` is the layer point shown at canvas px `offset` (for example the camera centre and the canvas centre). Rounding is done once per layer, so every item of a layer moves together in whole interface px. Raises an error for an unknown layer. A scale change re-rasterises the layer and can hit the raster size limit (error).

**Precision and range.** Positions (`cells.origin`, `at`, `from`, `to`) and `transform.origin` are kept as 64 bit doubles, so galaxy scale coordinates (around 10^9) keep whole unit precision. Each layer has an internal anchor: the first position of the spec (`cells.origin`, else the first ring, line, sprite or label), rounded down to whole units, or `{0, 0}` when that position lies within ±65536 units. The engine actually computes

```
px = round((u - anchor) * scale) + round(offset - (origin - anchor) * scale)
```

with the subtraction done in double before scaling. For layers near `{0, 0}` this is exactly the formula above. Every resulting pixel value (anchor relative, and the translation) must lie strictly inside ±2^30 (1073741824). A value outside raises a Lua error naming the layer, the item (`cells`, `ring.at`, `line`, `sprite.at`, `label.at`, `transform.origin`) and the value; it never wraps or collapses silently. In practice: keep one layer's content within ~2^30 px of its first position at the largest scale you use, and keep `transform.origin` within the same distance of the content. Sending positions relative to an anchor near the camera (as the SB2 galaxy map does) is still the cheapest option. `layerStats(name).anchor` shows the anchor.

#### `void` canvas:setLayerVisible(`String` name, `bool` visible)

Hidden layers cost nothing per frame. Raises an error for an unknown layer.

#### `bool` canvas:removeLayer(`String` name)

Returns whether a layer was removed.

#### `List<String>` canvas:layerNames()

Returns the names in draw order.

#### `Json` canvas:layerStats(`String` name)

Diagnostics: `rasterSize`, `rasterOrigin` (anchor relative px), `anchor` (layer units), `rasterScale`, `rasterMicros` (CPU raster time of the last rebuild), `tiles` (GPU textures), `visible`, `z` and `drawMicros` (CPU time of all layers of this canvas in the last frame). Returns `nil` for an unknown layer.

---

## Spec (schema `v = 1`)

Positions (`at`, `from`, `to`, `cells.origin`) are in **layer units**, for example universe coordinates. Sizes marked *px* are interface px and do not scale with zoom. Colours are palette indices. In Lua the palette index is the array position minus 1. Index 0 is always "empty": cells with value 0 are not drawn.

```lua
canvas:setLayer("territory", {
  v = 1,                      -- required
  z = "under",                -- "under" (default) | "over"
  palette = { {0,0,0,0}, {59,36,66}, {122,74,137}, {196,44,30}, {96,20,14}, "ffffff" },  -- max 64
  cells = {
    origin = {ux0, uy0}, size = 2, w = 96, h = 80,     -- w*h <= 262144
    data = "<base64>",        -- w*h bytes, row major, row 0 = lowest y; or a Lua array of numbers
    patterns = { ["255"] = { checker = {1, 3} } },     -- values >= #palette: 1 px checkerboard of two palette colours
    borders = {
      { a = 1, b = 3, color = 3, width = 2 },          -- between values 1 and 3 (centred on the shared edge)
      { a = 1, color = 2 },                            -- b omitted = towards empty or outside the grid
      { a = 3, b = "*", color = 2, width = 1 },        -- "*" = towards any other value
    },
  },
  rings  = { { at = {ux, uy}, r = 13, color = 3, outline = 4, dash = {3, 2} } },          -- r in px
  lines  = { { from = {ux, uy}, to = {ux, uy}, color = 5, width = 1, dash = {4, 2}, trim = 8 } },  -- trim in px
  dots   = { { line = 0, t = 0.55, speed = 0.1, sprite = "/path.png:frame" } },          -- or color = i, size = 3
  sprites= { { image = "/interface/sb2/map/badges.png:ore", at = {ux, uy}, offset = {7, 5} } },
  labels = { { at = {ux, uy}, offset = {14, 8}, lines = { {"Blockade", 3}, {"9 days", 5} }, box = {0, 2} } },
  fontSize = 8, font = "",    -- label font (default: the default font, size 8)
  transform = { scale = 3 },  -- optional initial transform (saves one raster)
})
```

Details:

- **cells**: each cell covers `[origin + i*size, origin + (i+1)*size)` in units. Its pixel edges are `round(edge * scale)`, so neighbouring cells never overlap or leave gaps. Every non-zero value needs a palette colour or a pattern.
- **borders**: drawn inside the cells along edges where the neighbour value differs. Towards an empty or outside neighbour, the full `width` lies inside the cell. Between two cells, the cell matching `a` takes `ceil(width/2)` px and the other cell takes `floor(width/2)` px. Rule priority: exact `(a, b)`, then reversed `(b, a)`, then wildcard `(a, "*")`. Within a class the earlier rule wins. `width` is 1–4.
- **rings**: midpoint pixel circle with radius `r` px. `dash = {on, off}` counts pixels around the ring. `outline` is a 1 px rim outside the ring, dashed the same way.
- **lines**: 1 px Bresenham line (`width` 1–4 thickens it across the major axis). `dash` counts steps along the line. `trim` px is removed at both ends, for example to keep a route off a star sprite.
- **dots**: drawn per frame at `t + speed * time` (wrapped to 0..1) along `lines[line]`. `line` is **0-based**, as in the design doc. Use a `sprite`, or `color` and `size` for a flat square.
- **sprites**: centred on `at` + `offset`, drawn per frame. A missing image is an error at `setLayer`.
- **labels**: box top-left at `at` + `offset` (y up). Up to 4 lines `{text, colour}`. `box = {fill, border}` with border optional. The engine does not translate texts; pass translated strings.
- Empty Lua tables (`{}`) are accepted as empty lists. Lua cannot store `nil` in a table, so for `borders.b` you omit the key.
- Use base64 for `cells.data` on big grids. A Lua array of numbers counts about 3 bytes per cell against the spec size limit.

## Limits

Each violation is a Lua error naming the layer and the limit.

| Item | Limit |
|---|---|
| layers per canvas | 8 |
| palette | 64 colours |
| cells | w × h ≤ 262 144 (512 × 512), size > 0 |
| borders | 1024 rules, width 1–4 |
| rings / lines / dots | 256 / 512 / 256 |
| sprites / labels | 512 / 64, ≤ 4 lines per label |
| spec size | 256 KiB (Json repr) |
| ring radius | 512 px |
| raster | ≤ 16 777 216 px (4096²) per layer; drawn as 2048 px texture tiles |

## Cost

These are CPU figures from `core_tests` (`CanvasLayerTest.Measure*`), clang -O3, on the author's machine. Each case adds 64 dashed rings and 64 dashed lines, at 3 px per unit:

| Layer | Raster | When |
|---|---|---|
| 96 × 80 cells (navigation console) → 576 × 480 px | ~0.35 ms | `setLayer`, scale change |
| 300 × 300 cells → 1800 × 1800 px | ~6.4 ms | `setLayer`, scale change |

Per frame, a layer costs one textured quad per tile (one tile up to 2048 px), plus one quad per dot or sprite and the label text. Nothing is allocated per frame. In game, `layerStats(name).drawMicros` shows the measured per-frame CPU time.

## Demo

`/scriptpane` (admin, `/admin` in single player) opens `/interface/opensb/canvaslayerdemo/canvaslayerdemo.config`. The demo has a territory grid with a contested checkerboard and a 2 px war border, a dashed blockade ring, a dashed route with a moving convoy dot, a labelled box and a sprite. The camera pans every frame through `setLayerTransform`, and stars are drawn with immediate calls after `canvas:clear()`. Buttons: zoom ±, toggle the under and over layers, and **300x300**, which replaces the map with a 300 × 300 cell layer and logs its raster time. The status line shows the raster size, raster time and per-frame draw time. `/scriptpane <asset path>` opens any ScriptPane config.
