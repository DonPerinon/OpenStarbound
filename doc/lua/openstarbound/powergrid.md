# powerGrid (sb2 F17 native power grid)

sb2 fork addition. A native power grid for Frackin' Universe power objects
(`/scripts/fupower.lua`): one graph per world built from the wires of the
registered nodes, one balance per network once a second, consumer
priorities, brownout/blackout with hysteresis, batteries with a working copy
in C++ and a fuel counter for generators.

FU objects are not changed. They keep calling `power.consume`,
`power.setPower`, `power.getTotalEnergy`, ...; a shim appended to FU
`fupower.lua` by the sb2 mod forwards those calls to the `powerGrid` table
below. Without the shim, with `enabled: false`, on a client or on vanilla
OpenStarbound, the FU code runs unchanged.

Design: `docs/power-grid-pipes.md` in the sb2 mod repository (sections 4 and 14).

## Enabling

The engine reads `/configs/sb2_grid.config`. The fork ships it with
`"enabled": false`, so a fork build without the sb2 mod behaves exactly like
FU. The sb2 mod ships its own `/configs/sb2_grid.config` (or a `.patch`)
with `"enabled": true`.

| Key | Default | Meaning |
|---|---|---|
| `schema_version` | 1 | other values disable the grid with an error in the log |
| `enabled` | false | master switch |
| `demand_window_s` | 5 | seconds of request history that make a consumer's demand |
| `partial_grace_s` | 10 | a network with a wire into an unloaded sector keeps its last allocation this long, then 0 |
| `restore_margin` | 0.10 | spare needed (on top of the demand) before a shed consumer returns |
| `restore_delay_s` | 3 | the spare must last this long |
| `batch_margin` | 0.10 | reserve on top of the average demand |
| `battery_discharge_limit` | null | fraction of capacity per second; null = unlimited like FU |
| `battery_sync_fraction` | 0.01 | write the battery working copy back to Lua after this change |
| `event_log_size` | 5 | state changes kept per network |
| `classes` | `life, defense, production, farming, comfort` | priority classes, first = shed last |
| `default_class` | `production` | class when nothing else matches |
| `class_by_object` | see file | object name -> class |
| `class_by_colony_tag` | `farming`, `machines` | first matching `colonyTags` entry -> class |

Invalid class names, an empty class list or an unknown `schema_version` are
errors (`[SB2] grid: config ... rejected, engine grid disabled (FU mode)`),
never a silent guess.

Step frequency: fidelity setting `powerGridUpdate` in `worldserver.config`
(`[60, 7]` at every level, once a second at 60 steps/s). The solver uses
the real elapsed time.

## Model

- **Node**: an object that called `powerGrid.register`. Types: `output`,
  `battery`, `input`, `relay` (FU `powertype`), `probe` (joins networks
  without a balance role, for monitors), anything else = `unknown` (joins,
  no balance role, one warning per object name).
- **Network**: connected component over wires between nodes, rebuilt only
  when the topology signature (nodes, wire links, conductivity) changes.
  Same rules as the FU flood fill: batteries are leaves (a battery between
  two networks feeds both, it does not join them), a node whose `isPower()`
  is falsy (switched-off `fu_conduit`) is cut out, non-power objects never
  join. Network id = smallest node position.
- **Balance** per network and interval `T`:
  1. settle the past interval: generation `S*T` minus what consumers really
     took; a surplus charges the batteries (lower `chargeOrder` first, evenly
     inside a group, overflow to the next), a deficit discharges them
     proportionally to their charge; generation beyond battery space is lost
     as in FU;
  2. available `E = S*T + battery energy`;
  3. consumers in priority order (class, manual order, entity id) get their
     whole need or nothing (first fit). Need = average request rate over
     `demand_window_s` × `T` × (1 + `batch_margin`), at least the largest
     single request in the window (FU machines consume in batches); a new
     consumer starts with `isn_requiredPower` and is never shed on that seed;
  4. what is left is a shared pool: any powered consumer (also one with zero
     demand, e.g. an idle FU machine that starts working) may take from it,
     first come first served as in FU.
- **Shedding** is immediate. **Restore** needs `need × (1 + restore_margin)`
  spare for `restore_delay_s`, and only one class comes back per solve.
- **States**: `ok`, `on_battery`, `brownout` (some consumers shed),
  `blackout` (consumers with demand exist, none powered), `partial`.
- **Batteries**: the stored energy lives in C++ during play; it is written
  back to FU `storage.storedenergy` by the shim on every battery update, by
  the engine (`sb2_powerGridSync`) after a change of `battery_sync_fraction`,
  and before the object unloads. FU `die()` reads the working copy, so a
  broken battery item keeps its charge.
- **Fuel counter**: `world.containerConsume` / `world.containerConsumeAt` on
  a registered `output` node add to a per item counter (FU generators eat
  fuel that way).

### Differences to FU fupower.lua (intentional)

| FU | Grid |
|---|---|
| first `consume` caller takes the energy | priority classes, whole-or-nothing, then a free pool |
| every member keeps its own copy of the network list, `fu_conduit` floods every second | one graph per world, rebuilt on change |
| generator buffer `W × dt` per update | budget per interval (1 s; FU generators run at `scriptDelta` 60, the same granularity) |
| a machine is powered from its first update | a new node joins at the next grid step (up to 1 s) |

Generation, consumption, battery capacity and all FU numbers are unchanged.

## Lua API

`powerGrid` exists in object scripts on the server and in world server
script contexts (`worldserver.config:scriptContexts`). It does not exist on
clients.

### World level (objects and world contexts)

#### `bool` powerGrid.available()

True when the engine grid is enabled.

#### `StringList` powerGrid.classes()

Priority classes, first = shed last.

#### `Json` powerGrid.networkInfo([`EntityId` entityId])

Network of the given node (object scripts: default self), or `nil`.

```
{
  now = 5321.4,                                                    -- grid clock (s), see below
  network = {x, y}, state = "brownout", partial = false, interval = 1.0,
  since = 12.0,                    -- grid time this network was first seen
  averageDraw = 312.5,             -- W really consumed on average since `since` (nil before the first settle)
  uptime = 0.97,                   -- fraction of tracked time in ok / onBattery (nil before the first settle)
  trackedSeconds = 5309.4,         -- time behind `uptime` (partial intervals excluded)
  fuelPerMinute = { coalore = 1.5 },                               -- items / min, see below
  supply = 420, demand = 380, allocated = 360, deficit = 40,      -- W
  batteryStored = 12400, batteryCapacity = 20300,                  -- J
  batteryRunwaySeconds = 2040,                                     -- nil unless draining
  generators = { {entityId, object, type, position, supply, fuel = {item = n}} },
  batteries  = { {entityId, object, type, position, stored, capacity, chargeOrder} },
  consumers  = { {entityId, object, type, position, class, order, demand, powered,
                  missing (W, when shed), shedAfterDeficit (W)} },   -- first to go first
  others     = { {entityId, object, type, position, conductive} },
  events     = { {time, state, deficit, shed} },                   -- last 5 changes
  fuel       = { coalore = 40 },
  classes    = {"life", ...}
}
```

`shedAfterDeficit`: the consumer stays on while the deficit is below the
demand of everything that is shed before it.

`now` is the grid clock: seconds since the world was loaded on the server
(the `now` of the last solve). Event `time` values use the same clock, so
`info.now - event.time` is the age of an event ("2 min ago"). It is **not**
`world.time()` and it restarts at 0 when the world is loaded again (the event
log is not saved either).

`since`, `averageDraw`, `uptime` and `trackedSeconds` are long run values the
solver accumulates from numbers it already has (no extra work per step):

- `averageDraw`: energy the consumers really took divided by the settled
  time. It is the average draw, not the demand (`demand` is the current
  demand over the last `demandWindow` seconds).
- `uptime`: share of settled time in which the network state was `ok` or
  `onBattery`. Intervals in `partial` count neither way.
- They live as long as the network id (`network`, the smallest node
  position): they restart when the world is loaded again or when the id
  changes (the smallest node is removed, or a merge or split leaves the
  network with another smallest node).

`fuelPerMinute`: per item, the sum over the network's generators of fuel
counted by `fuelConsumed` divided by the time since the generator was
registered (world load or placement), in items per minute. A generator
contributes only after 60 s. The grid does not see generator inventories, so
it cannot estimate the fuel **reserve**; a script that knows the stock
computes it as `stock / fuelPerMinute[item]` minutes.

#### `JsonArray` powerGrid.networks()

`{network, state, supply, demand, batteryStored, nodes, anyNode}` per network.

#### `Json` powerGrid.stats()

`{enabled, now, nodes, networks, topologyRebuilds}` (`now` as in
`networkInfo`).

#### `bool` powerGrid.setClass([`EntityId` entityId], `String` class, [`int` order])

Changes the priority of a node and stores it on the object as parameter
`sb2_grid = {v = 1, class, order}` (survives save and pickup). Returns
false for an unknown class or node.

#### `Json` powerGrid.nodeClass([`EntityId` entityId])

`{class, order}` or `nil`.

#### `JsonObject` powerGrid.fuelConsumed([`bool` reset])

Fuel items consumed by registered generators on this world since the last
reset, `{item = count}`.

### Node functions (object scripts only, act on the calling object)

| Function | FU equivalent |
|---|---|
| `bool register(Json config)` | `power.init()`; config `{type, requiredPower?, capacity?, stored?, conductive?, chargeOrder?}`. `requiredPower` defaults to the object's `isn_requiredPower`; class and order come from `sb2_grid` / config tables. Returns false when the grid is disabled. |
| `unregister()` | - (the engine also removes the node when the object unloads) |
| `bool registered()` | |
| `setConductive(bool)` | `isPower()` truthiness, conduit on/off |
| `setSupply(double watts)` | `power.setPower(W)` on a generator |
| `bool request(double joules)` | `power.consume(J)` |
| `double energy([bool excludeBatteries])` | `power.getTotalEnergy(excl)`: own budget + pool, 0 when shed |
| `double nodeEnergy()` | `power.getEnergy()` of self |
| `bool powered()` | false while shed |
| `Maybe<String> networkState()` | |
| `Maybe<double> batteryStored()` | `power.getStoredEnergy()` |
| `setBatteryStored(double)` | `power.setStoredEnergy` |
| `setBatteryCapacity(double)` | `power.setMaxEnergy` |
| `addBatteryEnergy(double)` | `power.receivePower` / `power.remove` |

The engine calls `sb2_powerGridSync(stored)` in a battery's script context
to write the working copy back.

### `String` sb.sha256(`String` data)

Hex SHA-256 of a string. Available everywhere `sb` is, including asset
`onLoad`/`postLoad` scripts; used by the shim hash guard.

## FU shim (belongs in the sb2 mod, not in the fork)

The shim must load after FU, so it ships with the sb2 mod (which `includes`
FU). Reference files for the port: `powergrid_shim/` next to this page.

| File in the sb2 mod | Content |
|---|---|
| `mod/scripts/sb2_grid/fupower_shim.lua` | `powergrid_shim/fupower_shim.lua` |
| `mod/scripts/sb2_grid/sb2_grid_postload.lua` | `powergrid_shim/sb2_grid_postload.lua` |
| `mod/_metadata` | add `"scripts": { "postLoad": ["/scripts/sb2_grid/sb2_grid_postload.lua"] }` |
| `mod/configs/sb2_grid.config` | the fork defaults with `"enabled": true` and `"fu_fupower_sha256": "2aa7bcc1a40b692ddbed8ed9d63bfdb24bc0c87955b8a1f5c93d5125f5d0ca5f"` |

How it works:

1. The postLoad script reads FU `/scripts/fupower.lua`, normalises CRLF to
   LF and hashes it with `sb.sha256`.
2. Hash equal to `fu_fupower_sha256`: it **appends** the shim to the FU file
   (`assets.add`). The FU code stays in the file above the shim; the shim
   saves the original functions and wraps them.
3. Hash different, or an engine without `sb.sha256`: nothing is changed, the
   log says `[SB2] grid: FU fupower.lua changed (expected <x>, got <y>),
   engine grid disabled until sb2 update`, and `/sb2_grid_shim.status`
   records `{mode = "fu", reason}` for the grid monitor.
4. At `power.init()` each object asks `powerGrid.available()`. True: it
   registers and every `power.*` call goes to the engine. False or no
   `powerGrid` table: every call runs the saved FU original.

The hash above is FU `scripts/fupower.lua` as of 2026-12-31 (sha1 of the
CRLF file `6b105089b2d66939a2be2ec1faeecf9b683fcf99`). After an FU update
that changes the file, compare the new FU code with the shim, update the
shim if needed and put the new hash in the config.

## Cost

`PowerGridTest.SolveCost` (release build, one base, 10 % generators, 10 %
batteries, 30 % conduits, 50-60 % consumers, every consumer requesting every
second, per grid step i.e. per second):

| Nodes | Steady solve | Solve with topology rebuild |
|---|---|---|
| 50 | 3-7 µs | 9-20 µs |
| 200 | 22-34 µs | 40-83 µs |
| 1000 | 140-205 µs | 230-350 µs |

(three runs on the author's machine while other builds were running)

The world step adds the wire scan of the registered objects (O(nodes +
wires)) and one Lua call per battery whose charge moved by 1 %. `LogMap`
key `server_<world>_power_grid` shows nodes, networks and the step time.
