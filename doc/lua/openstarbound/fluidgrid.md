# fluidGrid (sb2 F19 native fluid networks)

sb2 fork addition. Pipes, tanks and ports are objects that form **fluid
networks** by touching each other. A network holds one fluid, its volume is
the sum of its tanks and pipe segments, and its pressure is simply how full
it is (`content / volume`, 0-1). Object scripts pump fluid in (`push`) and
out (`pull`); the flow per second is capped by the weakest pipe tier in the
network.

Nothing in FU or vanilla changes. FU pumps, kheAA, liquid items and FU
machines stay as they are; sb2 objects (ports) move FU liquid items or world
liquid into and out of a network through Lua.

Design: `docs/power-grid-pipes.md` in the sb2 mod repository, section 6
(model P-B, phases R2/R3).

## Enabling

The engine reads `/configs/sb2_fluid.config`. The fork ships it with
`"enabled": false`: objects carrying an `sb2_fluid` parameter stay plain
objects and `fluidGrid.available()` is false. The sb2 mod ships its own
`/configs/sb2_fluid.config` (or a `.patch`) with `"enabled": true`.

| Key | Default | Meaning |
|---|---|---|
| `schema_version` | 1 | other values disable the networks with an error in the log |
| `enabled` | false | master switch |
| `tier_rates` | `[20, 80, 300]` | units per second through pipe tier 1, 2, 3 (higher tiers clamp to the last) |
| `direct_rate` | 300 | units per second of a network without pipes (tank right next to a port) |
| `pipe_volume` | 1.0 | volume of one pipe segment |
| `max_pipes_per_network` | 512 | further pipes are placed but stay unconnected (`over_limit`) |
| `max_networks_per_world` | 64 | further networks stay unconnected (`over_limit`) |
| `sync_fraction` | 0.01 | write a tank's content back to the object after it moved by this fraction of its capacity |

Invalid values (empty or non-positive `tier_rates`, zero limits, unknown
`schema_version`) are errors (`[SB2] fluid: config ... rejected, fluid
networks disabled`), never a silent guess.

Step frequency: fidelity setting `fluidUpdate` in `worldserver.config`
(`[30, 11]` at every level, twice a second at 60 steps/s). The step uses
the real elapsed time.

## Model

- **Node**: an object registered with the network, one of
  - `pipe`: volume `pipe_volume`, a `tier` (or explicit `rate`) that sets the throughput;
  - `tank`: volume = `capacity`;
  - `port`: no volume; the object a script uses to push and pull (pump, drain, container port, intake, outlet).
- **Registration** without a script: object parameter
  `"sb2_fluid" : {"type": "pipe", "tier": 1}` (or `{"type": "tank", "capacity": 1000}`).
  The engine registers it in `Object::init` on the server; the object needs
  no `scripts`. A scripted object may use the same parameter or call
  `fluidGrid.register{...}` (also from `init()`); registering again keeps
  the content the node holds.
- **Network**: connected component over the 4-neighbourhood of the occupied
  tiles of conductive nodes (no wires). Diagonal contact does not connect.
  Worlds wrap in x. The graph is rebuilt only when a node is added, removed
  or switched (`setConductive`), never periodically. Network id = smallest
  occupied tile of its nodes.
- **One fluid per network**. Fluid names are opaque strings; use the
  liquid name (`root.liquidConfig(id).config.name`, e.g. `"water"`) for
  liquids and the item name for FU gas items (`"fu_hydrogen"`). When two
  bodies with different fluids touch, the second one is **not joined**: it
  forms its own network, and both sides carry a `conflict` entry
  `{at, fluid, other}` ("pipe holds water, tank holds methane"). When one
  side runs empty, the next step joins them.
- **Pressure** = `content / volume`, equal everywhere in the network (no
  gradients). A tank's share is `content × capacity / volume`; ports hold
  nothing.
- **Flow**: per step interval `T` a network accepts at most `rate × T`
  units in and gives at most `rate × T` out; `rate` is the lowest pipe rate
  in the network (`direct_rate` without pipes). `push` and `pull` act
  immediately (O(1)); the step refreshes the budgets and the reported
  `inRate` / `outRate`.
- **States** of a network: `ok`, `empty`, `full`, `partial` (touches a tile
  in a sector that is not loaded; the loaded part works with its own share).
  States of a node: `connected`, `pending` (registered, network built at the
  next step, at most 0.5 s), `isolated` (switched off), `over_limit`.
- **Refusals** are readable: `push`/`pull` return 0 and leave
  `lastRefusal() = {reason, fluid?, networkFluid?}` with `reason` one of
  `pending`, `isolated`, `over_limit`, `not_registered`, `no_fluid`,
  `fluid_mismatch`, `no_storage`, `full`, `empty`, `throughput`.

### Persistence

Content lives in the nodes, not in a separate save structure (graph and
balance are derived on load):

- each node's share is written to the object parameter
  `sb2_fluid_state = {v = 1, fluid, amount}`
  - for nodes with `persist` (default: tanks) after it moved by
    `sync_fraction` of the capacity, at the fluid step;
  - for every node when the object unloads (`uninit`, before the sector is
    stored), only if it changed;
  - when the object is destroyed, **before** `die()` and the item drop: a
    tank with `"retainObjectParametersInItem": true` keeps its content in
    the item, and placing it again restores it;
- on registration the parameter wins over `content`/`fluid` in the config;
- a parameter with an unknown `v` is left untouched and the node is not
  registered (logged error), never overwritten;
- a broken pipe loses its share (≈ pressure × `pipe_volume`); the rest of
  the network keeps its content; an unloaded part keeps its share and joins
  again when it loads.

Nothing is created or destroyed by splitting, merging, unloading or
reloading (tests `ContentSurvivesSplitMergeAndReload`,
`OneFluidPerNetworkBlocksTheJoin`).

## Lua API

`fluidGrid` exists in object scripts on the server and in world server
script contexts. It does not exist on clients.

### World level (objects and world contexts)

#### `bool` fluidGrid.available()

True when the fluid networks are enabled.

#### `Json` fluidGrid.networkInfo([`EntityId` entityId])

Network of the given node (object scripts: default self), or `nil` for an
unknown node.

```
{
  network = {x, y}, state = "ok", fluid = "water",          -- fluid nil when empty
  content = 412.5, volume = 1040, pressure = 0.397,
  rate = 20, tier = 1, inRate = 18.0, outRate = 6.0,       -- units per second
  nodes = 37, pipes = 34, tanks = 1, ports = 2,
  partial = false,
  conflicts = { {at = {x, y}, fluid = "water", other = "methane"} },
  node = { entityId, object, type, state, position, volume, content, fluid,
           tier?, rate?, conflict?, limit?, lastRefusal? }
}
```

A node that is in no network returns `{network = nil, state = "isolated" |
"pending" | "over_limit", node = {...}}`.

#### `JsonArray` fluidGrid.networks()

The summary above (without `node`) for every network of the world.

#### `Maybe<EntityId>` fluidGrid.nodeAt(`Vec2I` tile)

Node occupying the tile.

#### `Json` fluidGrid.stats()

`{enabled, nodes, networks, rebuilds, pending, isolated, overLimit, conflicts}`.

#### `JsonArray` fluidGrid.tierRates()

`tier_rates` from the config.

### Node functions (object scripts only, act on the calling object)

| Function | Meaning |
|---|---|
| `bool register(Json config)` | `{type = "pipe" \| "tank" \| "port", tier?, rate?, capacity?, conductive?, persist?, fluid?, content?}`; `nil` = port. Saved `sb2_fluid_state` wins over `fluid`/`content`. False when disabled or invalid (logged). |
| `unregister()` | leave the network, share written to `sb2_fluid_state` (also automatic on unload) |
| `bool registered()` | |
| `setConductive(bool)` | valve: false = in no network |
| `double push(String fluid, double amount)` | accepted amount (0..amount); remove exactly that much from the source |
| `double, String pull(double amount, [String fluid])` | amount taken and its fluid; with `fluid` only that fluid |
| `bool, String canPush(String fluid)` | true, or false and the refusal reason |
| `Json lastRefusal()` | `{reason, fluid?, networkFluid?}` of the last refused push / pull, nil after a success |
| `Json content()` | own share `{fluid, amount}` |
| `Maybe<String> state()` | `connected`, `pending`, `isolated`, `over_limit` |

## Feeding and draining from FU (sb2 mod side)

FU keeps liquids as items in container slots (`liquidwater`, `liquidoil`,
...; `item.config.liquid` names the liquid, `root.liquidConfig(liquid).config.itemDrop`
the item, one item = 1 unit per `docs/power-grid-pipes.md` P5) and moves
world liquid with `world.destroyLiquid` / `world.spawnLiquid`. A port
script bridges that without touching FU. Sketch of a container port that
fills the network from its own slots and of an outlet that empties it into
the world (the mod adds the objects; nothing here is in the fork assets):

```lua
-- port: object with "sb2_fluid": {"type": "port"} and a small container
function update(dt)
  if not (fluidGrid and fluidGrid.available()) then return end
  for slot, item in pairs(world.containerItems(entity.id()) or {}) do
    local liquid = root.itemConfig(item.name).config.liquid
    if liquid then
      local name = type(liquid) == "number" and root.liquidName(liquid) or liquid
      local accepted = math.floor(fluidGrid.push(name, item.count))
      -- push accepts fractions; take whole items and give back the rest
      if accepted > 0 then
        world.containerConsumeAt(entity.id(), slot - 1, accepted)
      end
    end
  end
end

-- outlet: object with "sb2_fluid": {"type": "port"}, capped per second
function update(dt)
  if not (fluidGrid and fluidGrid.available()) then return end
  local taken, fluid = fluidGrid.pull(math.min(1, dt * self.maxPerSecond))
  if taken > 0 then
    world.spawnLiquid(object.position(), fluid, taken)
  end
end
```

When `push` accepts a fraction while the source works in whole items, the
script should push whole units (`math.floor` of the free space reported by
`networkInfo().volume - content`) or keep the remainder in `storage`.
Gases (`fu_hydrogen`, ...) are opaque fluid names like any other; which
fluids may be released into the world is a rule of the mod's outlet script.

### Suggested sb2 mod objects for the in-game test (not in the fork)

| Object | Parameters | Script |
|---|---|---|
| `sb2_pipe_t1` / `_t2` / `_t3` | 1×1, `"sb2_fluid": {"type": "pipe", "tier": 1..3}` | none |
| `sb2_fluid_tank` | 2×2 or 2×3, `"sb2_fluid": {"type": "tank", "capacity": 1000}`, `"retainObjectParametersInItem": true` | none (optional monitor) |
| `sb2_pipe_port` | 1×1, `"sb2_fluid": {"type": "port"}`, container 4 slots | port sketch above |
| `sb2_pipe_outlet` | 1×1, `"sb2_fluid": {"type": "port"}` | outlet sketch above |
| `sb2_valve` | 1×1, pipe with a script that calls `fluidGrid.setConductive(storage.open)` on interact / wire input | small |

Sprites: 16×16 pipe straight/corner frames would need a connection-aware
image; for the first test one plain 8×8-per-tile pipe image is enough.

## Cost

`FluidGridTest.UpdateCost` (release build, 10 pipelines, 70 % pipes, 10 %
tanks, 20 % ports, every port pushing or pulling once per step, per fluid
step i.e. per 0.5 s, including the port calls):

| Nodes | Steady step | Step with graph rebuild |
|---|---|---|
| 50 | 0.5-1.2 µs | 11-24 µs |
| 200 | 1.1-3.5 µs | 28-50 µs |
| 1000 | 11-15 µs | 160-310 µs |

(three runs on the author's machine.) The step is O(networks + tanks of
networks that changed); the graph rebuild is O(nodes × occupied tiles) and
runs only after a node was added, removed or switched. Scriptless pipes
cost nothing per tick. `LogMap` key `server_<world>_fluid_grid` shows
nodes, networks and the step time.
