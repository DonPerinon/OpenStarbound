# Entity dormancy (sb2 F64)

sb2 fork addition. A server script puts npcs and monsters of its world to
**sleep** for a while and wakes them later, without killing, despawning or
changing them. Typical use: the merchants and villagers of a station sleep
while a fight takes place on the station, so nobody can kill them, shoot them
or talk to them, and they come back with exactly the same stock, storage,
health, quests and position.

Design: `docs/station-assault.md` 3.7.2 and `docs/planet-conquest.md` in the
sb2 mod repository, engine row F64 in `docs/engine-fork.md`.

## What a dormant entity is

| Aspect | Dormant |
|---|---|
| simulation | no `update` at all: no script `update`, no behavior/AI, no movement (no gravity, no collisions), no status effect ticks (ephemeral effect timers stand still), no resource regeneration |
| damage | skipped by every hit test (projectiles, melee, explosions, damage areas) and by remote damage requests from clients; a dormant entity's own damage sources deal no damage |
| script queries | left out of `world.entityQuery`, `npcQuery`, `monsterQuery`, `entityLineQuery`, `npcLineQuery`, `world.entities` and the other query callbacks unless the options contain `includeDormant = true`; AI and turret scripts therefore never see it as a target |
| interaction | `interact` returns no action (nothing opens) |
| entity messages | `world.sendEntityMessage` to it fails with `"Entity is dormant"` (same as an unknown entity); `world.callScriptedEntity` still works |
| clients | with `hidden = true` (default) it leaves every client's view like an entity out of range (no death effects) and is sent again when it wakes; a client that joins while it is dormant never receives it. With `hidden = false` clients keep seeing it, frozen |
| F20 force fields | do not push it |
| state | untouched: `storage`, inventory, merchant stock, health, status effects, unique id, position |
| other lookups | `world.entityExists`, `entityPosition`, `entityType`, `world.entity(id)` and friends still see it |

**Dormancy is never saved.** The dormant set lives only in the running server
world. When the sector of a dormant entity is saved or unloaded, or the world
is unloaded or the server stops or crashes, the entity is stored exactly like
an awake one and is awake when it is loaded again. An entity that leaves the
world while dormant (removed, died, unloaded with its sector) is forgotten on
the next tick; an entity id reused later by another entity is never dormant.

Waking restores normal simulation on the next tick with the normal step time:
timers do not catch up on the time spent asleep.

## Lua API (server world only)

### `world.setEntitiesDormant(ids, dormant, [options])`

`ids`: list of entity ids. `dormant`: `true` to sleep, `false` to wake.
Returns `{ ok = {id, ...}, skipped = {{id, reason}, ...} }`.

Options (only used when `dormant` is `true`; validated always):

| Key | Default | Meaning |
|---|---|---|
| `wakeAfter` | 1800 | seconds of world time after which the entity wakes by itself (a safety net if the script that put it to sleep is gone); must be > 0, capped at 3600 |
| `tag` | `""` | free label, e.g. `"sb2_asl_<id>"`; see `world.dormantEntities(tag)` |
| `hidden` | `true` | `false` keeps the entity visible (frozen) to clients |

Invalid options (wrong type, `wakeAfter <= 0`, unknown key) raise a Lua error
and change nothing.

Skip reasons: `"not_found"` (no such entity in the world), `"kind:<type>"`
(only `npc` and `monster` can sleep; e.g. `"kind:player"`, `"kind:object"`,
`"kind:stagehand"`, `"kind:projectile"`), `"not_master"` (simulated by a client,
e.g. a player's pet). Sleeping an already dormant entity replaces its options
(tag, hidden, wakeAfter counted again). Waking an awake entity is `ok`.

Each call writes one `info` line to the log with the counts and the tag. A
`wakeAfter` that runs out writes a `warn` line; a dormant entity that dies is
a `warn` line (it should not happen), one that is removed or unloaded an
`info` line.

### `world.isEntityDormant(id)`

`true` when the entity is dormant.

### `world.dormantEntities([tag])`

Sorted list of dormant entity ids, all or only those with the given tag.

### `world.entityDormancy(id)`

`{ tag, hidden, wakeIn }` of a dormant entity (`wakeIn`: seconds left until
`wakeAfter` wakes it), or `nil`.

### Query option `includeDormant`

`world.npcQuery(pos, radius, { includeDormant = true })` also returns dormant
entities (e.g. to take a snapshot of who sleeps where).

## Example

```lua
-- director of a fight on a station
local ids = world.npcQuery(world_center, 2000, {})
local keep = {}
for _, id in ipairs(ids) do
  if not is_own_npc(id) then table.insert(keep, id) end
end
local result = world.setEntitiesDormant(keep, true, { tag = "sb2_asl_42", wakeAfter = 1800 })
-- ... fight ...
world.setEntitiesDormant(world.dormantEntities("sb2_asl_42"), false)
```

Feature-detect with `if world.setEntitiesDormant then ... end`.

## Cost

Nothing while no entity of the world is dormant. With dormant entities: one
hash lookup per entity per tick in the update loop and per candidate in hit
tests and script queries, one pass over the dormant set per tick.
