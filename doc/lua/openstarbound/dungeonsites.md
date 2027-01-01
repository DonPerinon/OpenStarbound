# Dungeon sites (sb2 F68)

sb2 fork addition. Server world scripts can list the dungeons placed on the
world: dungeon name, dungeon id, placement anchor and tile bounds. Vanilla Lua
only has `world.dungeonId(pos)` (a number without name or extent), so a script
had to guess the name and sample the bounds. Used by the sb2 mod for planet
sites (`docs/planet-conquest.md` 4.3).

All three callbacks are in the server `world` table only (world contexts,
server-side entity scripts). Feature-detect with `if world.dungeonSites then`.

## API

### `world.dungeonSites() -> [site]`

All sites of the world, sorted by dungeon id. Empty table when the world has
none (ship worlds, worlds without template dungeons).

### `world.dungeonSite(dungeonId) -> site | nil`

### `world.dungeonSiteAt(pos) -> site | nil`

Site of the dungeon id of the tile at `pos`; `nil` for meta ids (no dungeon
65535, player construction 65532, microdungeons 65533, ...), for ids without a
site and for tiles that are not loaded.

### Site

```lua
{
  name = "avianvillage",     -- dungeon definition name; nil for a legacy site beyond the template list
  dungeonId = 0,             -- 0 is a real id (the first template dungeon)
  anchor = {x, y},           -- placement position (x wrapped); nil for legacy sites
  bounds = {x0, y0, x1, y1}, -- inclusive tile bounds, see below
  protected = true,          -- current tile protection of the id
  source = "recorded",       -- "recorded" | "legacy"
  origin = "world",          -- "world" | "script" | "queued" | "legacy"
  legacy = false,            -- source == "legacy"
  nameGuess = false,         -- name guessed from the world template order (legacy)
  complete = true            -- false for legacy: bounds cover only sectors loaded so far
}
```

`bounds`: every tile with this dungeon id has `y0 <= y <= y1` and `x0 <= x <= x1`
after wrapping x into `[x0, x0 + width)`. `x0` is in `[0, width)`; `x1` can be
larger than `width - 1` when the dungeon crosses the world seam (use
`world.xwrap`). Recorded bounds are the union of the generator's part bounding
boxes, so they contain every marked tile and may include a few unmarked tiles
of parts that do not mark the dungeon id.

## How sites are recorded

- **World template dungeons** (the `dungeons` of the planet layers, the primary
  dungeon of instance worlds): recorded when the world is created and the
  dungeon is placed, with its id, name and anchor.
- **`world.placeDungeon` / `world.tryPlaceDungeon` with an id**: recorded on
  success. Without an id the tiles are not marked and there is no site.
- **`world.enqueuePlacement` with an id**: recorded when the queued
  microdungeon is placed (bounds of the tiles that got the id). Biome
  microdungeons without an id are not sites.
- Placing a second dungeon with the same id unions the bounds and takes the
  newer name and anchor.

The record lives in the world metadata as `sb2DungeonSites`
`{ v = 1, legacy, sites = [...] }` and is saved with the world. An unknown
version or a malformed entry makes the world refuse to load (no silent loss).

## Worlds created before F68 (legacy)

A world saved without `sb2DungeonSites` is marked `legacy`. Every sector that
finishes loading is scanned once per session (1024 tiles) for real dungeon ids
and grows that id's site: `source = "legacy"`, `complete = false`, no anchor,
bounds of the marked tiles seen so far, and the name guessed from the world
template dungeon list by id order (`nameGuess = true`; wrong if a template
dungeon failed to place). The learnt sites and the legacy flag are saved with
the world. Dungeons placed later on a legacy world are recorded normally.

## Cost

- Recording: once per placement, O(part count).
- `dungeonSites()`: O(sites), a few sites per world; nothing runs while no
  script calls it.
- `dungeonSiteAt(pos)`: one tile read and one map lookup.
- Legacy worlds only: one pass over 1024 tiles per sector the first time it
  loads in a session (microseconds, next to the sector deserialisation).
- Metadata: about 150 bytes per site.

Log: `sb2 F68: world '<id>' dungeon site <id> '<name>' (<origin>) bounds ...`
(info) per recorded site; one info line when a legacy world loads.
