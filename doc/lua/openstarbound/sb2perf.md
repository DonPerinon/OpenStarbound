# sb2perf: script update timing (Starbound 2.0, F18)

Engine-side measurement of how long the Lua `update` of each scripted entity takes on the
server, grouped by entity type and script path. Built for measuring Frackin' Universe power
(`/scripts/fupower.lua`, `fu_conduit`, batteries) in large bases. It is not a Lua API; it is a
server admin command plus a config switch.

Timing is **off by default**. When off, each hook costs one relaxed atomic load and one branch.

---

#### What is measured

- **Script update**: the time of the Lua `update` call of master entities in server worlds:
  objects, NPCs, monsters, stagehands and vehicles. Only ticks where the script actually runs
  (respecting `scriptDelta`) are sampled, so percentiles are per real update.
- **`world.callScriptedEntity`**: every call on a server world is counted and timed per
  **target** entity (`calls`, `callMs`). Time spent in the callee also appears in the
  caller's update time, because the call runs inside it.
- **Ticks**: each server world tick, so `ms/tick` is total script update time divided by
  the number of ticks of that world inside the window.

Not measured: player, projectile, item drop and world script context updates, and the client
side of a singleplayer game (only the server world thread).

All values are kept in a rolling window (default 10 s); per entity at most 4096 samples.

---

#### Config

In `starbound.config` (or `starbound_server.config`):

```json
"sb2ScriptTiming" : true,
"sb2ScriptTimingWindow" : 10
```

Both are optional. Read when the universe server starts. `/sb2perf on|off` changes it at runtime.

---

#### Command `/sb2perf`

Admin command (server side, needs `/admin` unless `allowAdminCommandsFromAnyone`). The name is
`sb2perf`, not `sb2 perf`, so it does not clash with a mod command `/sb2`.

| Usage | Effect |
|---|---|
| `/sb2perf` or `/sb2perf show` | totals per world, top 15 script paths and top 10 entities by total time in the window |
| `/sb2perf on` / `off` | start / stop sampling (samples are kept when stopping) |
| `/sb2perf reset` | clear all samples |
| `/sb2perf dump` | write `<storage>/sb2_perf/<yyyy-mm-dd_hh-mm-ss>.json` (all worlds, paths and entities) and `<same>_paths.csv` |

Example output line for a path:

```
0.412 | 18/41/97/310 | 60x3600 | 1200 | object /scripts/fupower.lua,/objects/power/...
```

= ms per tick | p50/p95/p99/max in microseconds | entities x updates | callScriptedEntity calls
on these entities | type and scripts.

The LogMap (debug overlay, `/debug`) also shows `server_<worldId>_script_ms` once per second:
ms per tick, number of updates and callScriptedEntity per second.

---

#### Dump format (`version: 1`)

```json
{
  "version": 1,
  "windowSeconds": 10,
  "worlds":   [{"world", "ticks", "updates", "totalMs", "msPerTick", "scriptedCalls", "scriptedCallsPerSecond"}],
  "paths":    [{"type", "scripts", "entities", "updates", "totalMs", "msPerTick", "p50Us", "p95Us", "p99Us", "maxUs", "scriptedCalls", "scriptedCallMs"}],
  "entities": [{"world", "entityId", "type", "name", "scripts", "updates", "totalMs", "msPerTick", "p50Us", "p95Us", "p99Us", "maxUs", "scriptedCalls", "scriptedCallMs"}]
}
```

Paths and entities are sorted by `totalMs` descending. Percentiles are nearest-rank.

---

#### Overhead

Off: one atomic load and branch per scripted entity update and per `callScriptedEntity`.
On: two `steady_clock` reads, one mutex and a deque append per update (well under 1 us),
plus a once-per-second LogMap summary per world. `/sb2perf show` and `dump` sort the window's
samples and take a few milliseconds on large bases.
