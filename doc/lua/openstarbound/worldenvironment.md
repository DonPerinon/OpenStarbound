# World environment (sb2 F47)

sb2 fork addition. Server scripts can change a world's environment at runtime
without changing its planet type:

- the hazard list (`environmentStatusEffects`, the status effects every
  entity on the world gets, e.g. Frackin' Universe `ffbiomeheat2`),
- `airless` (breathability and the atmosphere of the sky),
- the weather pool (taken from another biome, as `setPlanetType` does).

The server is authoritative. Each change rewrites a copy of the world's
`VisitableWorldParameters` (standard fields only), sends the existing
`WorldParametersUpdatePacket` to every client on the world, rebuilds the
weather domains when the pool changed, and updates the sky when `airless`
changed. The new parameters are saved with the world template in the world
metadata, so a world saved by the fork loads in upstream OpenStarbound in its
last state. No new packets, no protocol change.

The first change keeps a snapshot of the original effects, airless flag and
weather pool (world metadata key `sb2Environment`); `world.resetEnvironment()`
restores it exactly. `world.setPlanetType` (vanilla terraformer) makes the
change final and drops the snapshot.

The universe mirrors the environment into the celestial database (like
`setPlanetType` mirrors the type name): `celestial.visitableParameters(coord)`,
the navigation and the planet info show the new effects, `airless`, weather
pool and primary biome, and `sb2_` flags set with `world.setCelestialFlag`
appear in `celestial.planetParameters(coord)`. Clients drop their cached entry
(`PlanetTypeUpdatePacket`). The mirror runs again every time the world loads,
so the celestial entry heals if the server stopped between the two saves.

Design: `docs/terraforming.md` sections 3, 8, 13 and 18 in the sb2 mod
repository, engine row F47 in `docs/engine-fork.md`.

## Enabling

The engine reads `/configs/sb2_environment.config`. The fork ships it with
`"enabled": false`: every setter returns `false, "world environment changes are
disabled ..."` and nothing changes, so a fork build without the sb2 mod behaves
like upstream. The sb2 mod enables it with a patch
(`/configs/sb2_environment.config.patch`):

```json
[ { "op": "replace", "path": "/enabled", "value": true } ]
```

| Key | Default | Meaning |
|---|---|---|
| `schema_version` | 1 | other values disable the feature with an error in the log |
| `enabled` | false | master switch |
| `mirror_to_celestial` | true | mirror changes into the celestial database |
| `mirror_planet_type` | true | after `world.setPlanetType` also mirror effects, `airless` and primary biome (vanilla mirrors only the type name and weather pool) |
| `max_effects` | 32 | most names `setEnvironmentStatusEffects` accepts |
| `celestial_flag_prefix` | `"sb2_"` | `setCelestialFlag` names must start with it |

The config name is deliberately not `sb2_terraform.config`: that path belongs
to the mod's own terraforming rules.

## Calls

All setters are server side only (`world.isServer()`), need build permission
for the calling connection (server scripts always have it), and return
`true`, or `false` and the reason. On `false` nothing changed. Refusals of
invalid input are also logged as `[SB2] environment: ...` warnings.

---

#### `Json` world.environmentParameters()

Current environment, `nil` on worlds without visitable parameters (ships).

```lua
{
  type = "TerrestrialWorldParameters",   -- or Asteroids..., FloatingDungeon...
  typeName = "moon",                      -- planet type
  primaryBiome = "moon",                  -- terrestrial only
  threatLevel = 4,
  environmentStatusEffects = {"biomeairless", "ffbiomeheat2"},
  airless = true,
  breathable = false,
  weatherPool = {{0.5, "clear"}, {0.5, "fuheatblast3"}},
  weatherBiome = "desert",                -- only after setWeatherFromBiome
  terraformed = false,                    -- vanilla setPlanetType flag
  modified = true,                        -- original snapshot or sb2 flag present
  original = {                            -- only while a snapshot exists
    environmentStatusEffects = {...}, airless = true, weatherPool = {...}
  },
  celestialFlags = {sb2_stabilized = true},
  enabled = true                          -- sb2_environment.config enabled
}
```

---

#### `bool, String` world.setEnvironmentStatusEffects(`List<String>` effects)

Replaces the hazard list. Every name must be a unique status effect known to
the assets; an unknown name (for example after a Frackin' Universe update)
refuses the whole call with `unknown status effect 'x'`. Duplicates are
dropped. An empty list removes all hazards. Entities pick the new list up on
their next status update.

---

#### `bool, String` world.setAirless(`bool` airless)

Sets the world's `airless` flag: `breathable` everywhere except dungeons with
their own `setDungeonBreathable` override. Also switches the sky between
atmospheric and atmosphereless, as `setPlanetType` would.

---

#### `bool, String` world.setWeatherFromBiome([`String` biome])

Replaces the surface weather pool with the pool of `biome`, picked from the
world seed and threat level the same way `setPlanetType` picks it. A biome
without weather gives an empty pool (no weather). `nil` restores the world's
original pool. Non-surface weather domains (layers with their own biome
weather) are kept. An unknown biome is refused.

---

#### `bool, String` world.resetEnvironment()

Restores effects, `airless` and weather pool from the original snapshot and
forgets the snapshot. Without a snapshot it changes nothing and returns
`true`. Celestial flags are not touched.

---

#### `bool, String` world.setCelestialFlag(`String` name, `Json` value)

Stores `value` under `name` in the planet's celestial json parameters
(`celestial.planetParameters(coord)[name]`), e.g. `sb2_stabilized = true`.
`nil` removes the flag. The name must start with `celestial_flag_prefix`
(`sb2_`), so generator parameters cannot be overwritten. Kept in the world
metadata and mirrored again on every load. Only celestial worlds have a
celestial entry; on other worlds the flag is kept but never mirrored.

## Notes

- Hazards and breathability are per world: the engine ignores the position
  (`WorldTemplate::environmentStatusEffects`). Positional exceptions under a
  dome are the F20 follow-up (`docs/terraforming.md` 8.3), not part of F47.
- The mod remains the owner of its own terraforming state (`sb2_tf` world
  property); the engine snapshot exists so the environment can always be
  restored even if the mod's state is lost.
- Cost: one parameters packet per client and one celestial write per change;
  nothing runs per tick.
