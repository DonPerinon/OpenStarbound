# World conversion (sb2 F48)

sb2 fork addition. A server script queues a **conversion job**: a mapping of
liquids, materials and mods applied to every tile of an area (the whole world,
its surface or a rectangle). Typical use is terraforming: ice becomes water,
acid lakes become water, lava becomes stone.

The engine does the work lazily, so no script ever scans tiles:

- sectors (32 x 32 tiles) that are **loaded** when the job is queued are
  converted a few per server tick within a budget (`tiles_per_tick`,
  `ms_per_tick`);
- sectors that are **not loaded** are converted when they load (from disk or
  when they are generated), on the next tick, ahead of the budgeted backlog;
- every job remembers the sectors it converted (a bitset), so a sector is
  converted **once per job**, never twice, even across unloads and saves.

Jobs live in the world metadata (key `sb2Conversion`, `version: 1`), so a save
and reload in the middle of a job continues where it stopped. A world whose
`sb2Conversion` has an unknown version refuses to load (no silent loss of
jobs). Tiles reach the clients through the normal tile update packets
(`TileArrayUpdatePacket`), exactly like a block placed by a player. No new
packets, no protocol change.

Design: `docs/terraforming.md` sections 8, 12, 13, 15 and 18 in the sb2 mod
repository, engine row F48 in `docs/engine-fork.md`.

## What is never touched

Checked per tile, for every job:

| Tile | Why |
|---|---|
| `dungeonId == ConstructionDungeonId` (65532) | placed by a player (block, background wall). The whole cell is skipped, liquid included, so water in a player tank or a player wall of ice stays as it is |
| tile of a protected dungeon (`world.setTileProtection(id, true)`, outposts, missions) | protected content |
| tile with something rooted in it (object material space, plant root) | converting it would break the object or plant |
| inside a `protect` circle of the job | e.g. the colony holding around the terraforming core (`protect_radius`) |
| `dungeonId == DestroyedBlockDungeonId` (mined by a player), unless the job's `skip` leaves out `"modified"` | a block mined in front of a player background wall loses the construction mark; skipping mined cells keeps such walls |
| any dungeon tile, only when `skip` contains `"dungeons"` | opt-in |

Objects standing on converted ground can still fall when their anchor block
becomes a liquid (they drop as items, as with any block change); use
`protect` circles around bases.

## Enabling

The engine reads `/configs/sb2_world_conversion.config`. The fork ships it with
`"enabled": false`: `world.queueConversion` returns
`false, "world conversion is disabled ..."`, jobs already stored in a world are
kept unchanged and not processed, and the biome reapplication (below) keeps
its upstream behaviour. The sb2 mod enables it with a patch:

```json
[ { "op": "replace", "path": "/enabled", "value": true } ]
```

| Key | Default | Meaning |
|---|---|---|
| `schema_version` | 1 | any other value: config rejected, conversion stays off, error in the log |
| `enabled` | `false` | master switch |
| `tiles_per_tick` | 4096 | tile budget of one server tick (4 sectors) |
| `ms_per_tick` | 1.0 | time budget of one server tick |
| `max_jobs` | 8 | jobs per world (active, complete and failed); a full list forgets its oldest complete job, with none complete the queue is refused |
| `max_protect` | 16 | protect circles per job |
| `reapply_biome_filter` | `true` | F21 change, see below |

The fidelity settings in `worldserver.config` may override the budget with
`conversionTilesPerTick` and `conversionMsPerTick`.

Work is done in whole sectors and the budget is checked after each sector, so
a tick converts at least one sector when there is work and can go over the
tile budget by less than one sector (1024 tiles).

## Lua API (server)

Available to world scripts and server entity scripts (`world.*` on the
server). Changing calls need build permission on the world.

#### `bool, String` world.queueConversion(`Json` spec)

Queues a job. Returns `true`, or `false` and the reason (nothing queued).

```lua
local ok, err = world.queueConversion({
  id = "sb2_tf_hydro_1",               -- unique per world, at most 64 bytes
  area = "surface",                    -- "world", "surface" or {x1, y1, x2, y2}
  liquids = { poison = "water", tarliquid = "none" },
  materials = {
    ice = { liquid = "water", background = "dirt" },
    snow = "dirt",
    magmarock = "none"
  },
  mods = { snow = "grass", tundragrass = "none" },
  skip = { "modified" },               -- optional, see below
  protect = { { center = {x, y}, radius = 60 } }
})
```

| Field | Meaning |
|---|---|
| `id` | name of the job, used by `conversionStatus` and `cancelConversion` |
| `area` | `"world"`: every tile. `"surface"`: from the lowest row of the surface layer (its `layerMinHeight`) to the top. `{x1, y1, x2, y2}`: tiles with `x1 <= x < x2`, `y1 <= y < y2`; x wraps around the world, y is clamped |
| `liquids` | `from = to`; `"none"` removes the liquid. Level, pressure and the endless source flag of oceans are kept |
| `materials` | `from = to` for both layers; `"none"` empties the layer (and drops its mod). `from = { liquid = x }` turns a foreground block into a full tile of liquid `x`; the background of the same material becomes `background` (a material or `"none"`) or stays when `background` is not given. New blocks get the biome hue and the default colour; a mod the new material cannot carry is dropped |
| `mods` | `from = to` on both layers; `"none"` removes the mod |
| `skip` | extra tiles to leave alone: `"modified"` (mined by a player), `"dungeons"` (any dungeon). `"construction"` and `"protected"` are always on. Default when the field is missing: `{"construction", "protected", "modified"}` |
| `protect` | circles left alone, tile centres within `radius` of `center` (x wraps) |

Rules checked when queueing (the reason names the field):

- names must exist (liquids, real materials, real mods); unknown fields are
  refused;
- at least one mapping;
- no chains: a target may not also be a source of the same job
  (`poison = "water", water = "none"` is refused). Every mapping is applied
  once to the original value of a tile, so re-running a job on converted
  tiles changes nothing.

**Idempotent re-apply.** Queueing the same `id` with the same spec again
(also after the job completed) returns `true` and changes nothing, so the mod
can queue its jobs every time the world loads. The same `id` with a different
spec is refused (`cancelConversion` first).

#### `Json` world.conversionStatus([`String` id])

With an id: the job, or `nil` when unknown (never queued or cancelled).

```lua
{
  id = "sb2_tf_hydro_1",
  seq = 3,                 -- queue order on this world
  status = "active",       -- "active", "complete" or "error"
  error = nil,             -- reason when status is "error"
  sectorsDone = 41,
  sectorsTotal = 1250,     -- sectors overlapping the area
  progress = 0.0328,       -- sectorsDone / sectorsTotal
  tilesChanged = 18342,
  spec = { ... }           -- the normalized spec
}
```

A job completes when every sector of its area was converted, which for
`"world"` or `"surface"` means after the players visited every part of the
world; until then it stays `active` and costs nothing while its sectors are
not loaded. `"error"` means a name of the spec no longer resolves (an asset
mod was removed) or the world size changed; the job is kept with its progress
and retried on the next load.

Without an id: every job plus the cost of the last tick.

```lua
{
  enabled = true,
  queuedSectors = 12,
  lastTick = { sectors = 4, tiles = 4096, changed = 1730, micros = 260 },
  jobs = { {...}, ... }
}
```

#### `bool` world.cancelConversion(`String` id)

Stops and forgets the job (active, complete or failed). Tiles already
converted stay converted. Returns `false` for an unknown id. The id can be
queued again afterwards.

## Biome reapplication filter (F21 change)

While the conversion is enabled and `reapply_biome_filter` is `true`, the
vanilla biome reapplication (`world.addBiomeRegion`, `world.expandBiomeRegion`,
the Frackin' Universe terraformer) leaves player built tiles
(`ConstructionDungeonId`) and tiles of protected dungeons alone: their blocks
and mods stay, only the tile's biome index changes. Upstream replaced any
block of the old biome's materials, also a player's sand wall on a desert.

## Cost

Measured by `Sb2WorldConversionTest.MeasuredCost` (release build, clang -O3,
one core of a desktop CPU), a 1024 x 512 world (512 sectors) where every tile
is converted, default budget of 4096 tiles:

| Case | per sector | per tick (4 sectors) avg / max |
|---|---|---|
| ice -> dirt, inside `world.update` | ~145 us | ~0.58 ms / 0.8 ms |
| ice -> water + dirt background, inside `world.update` | ~150 us | ~0.6 ms / 1.05 ms |
| second job over the already converted world (scan, nothing changes) | ~14 us | ~0.06 ms |
| no queued sector | 0 | 0 |

A real terraforming job changes a small part of a sector (ice and acid
pockets), so a tick costs between the scan and the full-change numbers. The
time budget (`ms_per_tick`) is checked after every sector, so a slow machine
does fewer sectors per tick rather than a longer tick.

## Limits

- The world template's ocean liquid is not changed: mining a block below the
  original ocean level of a converted acid ocean refills it with acid (the
  biome change, F21/`setPlanetType`, is the tool for that).
- Liquid that flows into a converted sector later (from a sector of the
  area the job has not reached yet, or from outside the area) is not
  converted there; its own sector is converted when it loads.
- A job is a one shot pass; to apply a mapping again after the job completed,
  cancel it and queue it again.
