# forceField (sb2 F20 force fields)

sb2 fork addition. A force field is a circle or an axis aligned rectangle
(`FieldRegion`) owned by an object. While it is online it

- stops projectiles that cross its boundary, with a team filter per
  direction (by default: hostile projectiles going in are stopped, allies
  pass both ways, anything fired from inside going out passes);
- pushes hostile monsters and NPCs out (players are never pushed);
- pays for every stopped hit from a capacitor; the capacitor recharges from
  the F17 power grid (`powerGrid`, class `defense`), from the owner script,
  or for free;
- collapses at zero charge (`overload`), when the grid cannot cover its idle
  draw (`power`, brownout or blackout) or when a script fed field runs dry
  (`depleted`), and comes back after a cooldown once it is powered and
  charged to `restore_fraction`.

The server is authoritative. Each owner object carries a small replica of
its fields in the scripted animation parameter `sb2_fields`, so clients draw
the field, can let a mod draw its own look, and stop their own (client
mastered) projectiles the same way the server stops the others. No new
packets: vanilla and older clients simply ignore the parameter.

Design: `docs/power-grid-pipes.md` section 8 in the sb2 mod repository,
engine row F20 in `docs/engine-fork.md`.

## Enabling

The engine reads `/configs/sb2_fields.config`. The fork ships it with
`"enabled": false`: `forceField.create` returns `nil, "force fields are
disabled ..."` and nothing runs, so a fork build without the sb2 mod behaves
like vanilla. The sb2 mod enables it with a patch:

```json
[ { "op": "replace", "path": "/enabled", "value": true } ]
```

| Key | Default | Meaning |
|---|---|---|
| `schema_version` | 1 | other values disable fields with an error in the log |
| `enabled` | false | master switch |
| `max_fields_per_world` | 8 | `create` fails beyond this |
| `allow_overlap` | false | `create` / `configure` fail when shapes overlap |
| `max_radius` | 64 | circles |
| `max_size` | [128, 128] | rectangles |
| `base_w` | 20 | idle draw = `base_w + w_per_tile * perimeter` (W) |
| `w_per_tile` | 0.5 | per tile of perimeter |
| `j_per_damage` | 4 | joules drained per point of stopped damage |
| `capacity` | 20000 | capacitor (J) |
| `recharge_w` | 200 | recharge rate while powered (W, on top of the idle draw) |
| `collapse_cooldown_s` | 30 | after `overload` / `depleted`, counted while powered |
| `restore_fraction` | 0.5 | charge needed to come back online |
| `power_grace_s` | 0.5 | the capacitor carries the idle draw this long before a `power` collapse |
| `power_restore_delay_s` | 3 | power must be back this long before a `power` collapse ends |
| `min_hit_damage` | 1 | a stopped projectile costs at least this much damage |
| `max_remote_absorb` | 5000 | clamp for client reported hits (co-op is trust based) |
| `query_margin` | 6 | tiles around a field searched for projectiles and actors |
| `hostile_push_speed` | 10 | minimum outward speed given to a pushed hostile |
| `hit_offset` | 0.25 | a stopped projectile is moved this far to the outside of the boundary it hit |
| `reap_blocked_projectiles` | true | stopped projectiles die with their `actionOnReap` (explosion at the shield); false = they vanish |
| `replicate_interval_s` | 0.25 | charge / hit updates to clients at most this often (state changes at once) |
| `drain_window_s` | 5 | averaging window of `drainWatts` |
| `event_log_size` | 8 | events kept per field |
| `default_visual` | outline | look for fields without their own `visual` |

The world log map shows `server_<world>_fields` with the field count,
projectiles checked and blocked, actors pushed and the cost of the step in
microseconds (`/sb2perf` style).

## Object API (server side object scripts)

#### `bool` forceField.available()

True when fields are enabled on this world.

#### `FieldId, String` forceField.create(`Json` settings)

Creates a field owned by this object. Returns the id, or `nil` and the reason
(disabled, `max_fields_per_world`, overlap, too large). Malformed settings
raise a Lua error. Settings:

| Key | Default | Meaning |
|---|---|---|
| `shape` | required | `{type = "circle", radius = r}` or `{type = "rect", size = {w, h}}`; `offset = {x, y}` from the object position, or `center = {x, y}` in world coordinates |
| `team` | `"friendly"` | team the field protects: a team type name or `{type = "enemy", team = 3}`; a projectile / actor is *hostile* when its team can damage this team |
| `projectilesIn` | `"hostile"` | `"none"`, `"hostile"`, `"all"`: what is stopped going in |
| `projectilesOut` | `"none"` | the same for going out (`"hostile"`: a hostile inside cannot shoot out) |
| `blockHostiles` | true | push hostile monsters and NPCs out |
| `power` | `"grid"` | `"grid"`, `"script"`, `"free"` (see below) |
| `capacity`, `rechargeWatts`, `idleWatts`, `joulesPerDamage`, `collapseCooldown` | config | per field overrides |
| `charge` | capacity | initial charge (J), e.g. restored from `storage` |
| `enabled` | true | start disabled |
| `visual` | `default_visual` | client look, see below |

Power modes:

- `grid`: the owner must be a grid node (`powerGrid.register{type = "input",
  requiredPower = ...}` with class `defense`, or the FU shim). The field
  requests its idle draw every step and the recharge on top; when the idle
  request fails for `power_grace_s` the field collapses with reason `power`.
  If the grid is off or the owner is not a node the field runs as `script`
  and reports `effectivePower = "script"`.
- `script`: the idle draw comes out of the capacitor; the script feeds it
  with `forceField.charge`, e.g. from FU `power.consume`.
- `free`: recharges at `rechargeWatts` with no source (admin, tests).

#### `bool, String` forceField.configure(`FieldId` id, `Json` settings)

Changes any of the settings above (resize, move, flags) on a field of this
object; keys not given keep their value. Charge is kept (clamped to the new
capacity).

#### `bool` forceField.setEnabled(`FieldId` id, `bool` enabled)

Disabled fields draw nothing and stop nothing. Re-enabling boots like a
collapse: online once `restore_fraction` is charged and power is settled.

#### `bool` forceField.remove(`FieldId` id)

#### `bool` forceField.charge(`FieldId` id, `double` joules)

Adds energy (capped at capacity). `setCharge(id, joules)` sets it.

#### `List<FieldId>` forceField.owned()

Fields of this object. Fields are removed when the object uninits (after
its script `uninit`, so the script can still read `status` there).

#### Callback `sb2_fieldEvent(event)`

Called on the owner script for `created`, `collapsed`, `restored`,
`unpowered`, `powered`, `enabled`, `disabled`:
`{seq, time, field, type, state, reason}`.

## World queries (objects and world script contexts)

#### `Json` forceField.status(`FieldId` id)

```
{ id, owner, shape, team, projectilesIn, projectilesOut, blockHostiles, enabled,
  state = "online" | "collapsed" | "disabled",
  reason = "none" | "overload" | "power" | "depleted",
  power, effectivePower, powered,
  charge, capacity, fraction, idleWatts, rechargeWatts, joulesPerDamage,
  drainWatts,          -- averaged absorbed power
  timeToCollapse,      -- seconds at the current fire, only when draining
  cooldown, hits, absorbedDamage, lastHit, events }
```

#### `List<FieldId>` forceField.fieldsAt(`Vec2F` position)

#### `Json` forceField.list()

`[{id, owner, state, shape}]`

#### `Json` forceField.stats()

`{enabled, fields, online, maxFields, projectileChecks, blockedProjectiles, pushedActors}`

## Projectile options

A projectile config or spawn parameter `sb2_field` changes how fields treat
it: `{"ignore": true}` passes every field (scripted effects, phasing
weapons), `{"drain": 2.0}` multiplies the drain (raid "disruptor").

## Look

With `visual.style = "outline"` (default) the client draws the boundary as a
thin fullbright line with a moving shimmer and a faint fill, brighter for a
moment after a hit and fainter at low charge. Nothing is drawn while the
field is collapsed or disabled. Keys: `color` [r, g, b, a], `hitColor`,
`width` (pixels), `fill` (alpha 0..1), `shimmer` (0..1), `segments`
(circle).

With `visual.style = "none"` the engine draws nothing. The object's
`animationScripts` (scripted animator, client side) read
`animationConfig.animationParameter("sb2_fields")`, an array of

```
{ v = 1, id, shape = {type, center, radius | size}, team, in, out, hostiles,
  state, reason, fraction, hits, lastHit, visual }
```

and draw their own look with `localAnimator.addDrawable`; `hits` growing
means a new hit at `lastHit`.

## Example generator script

```lua
function init()
  powerGrid.register({type = "input", requiredPower = 60})
  powerGrid.setClass(nil, "defense", 0)
  local id, err = forceField.create({
    shape = {type = "circle", radius = config.getParameter("fieldRadius", 12), offset = {1, 1}},
    charge = storage.fieldCharge
  })
  if not id then sb.logWarn("field: %s", err) end
  self.field = id
end

function update(dt)
  if self.field then
    local s = forceField.status(self.field)
    storage.fieldCharge = s.charge
    object.setOutputNodeLevel(0, s.state == "online")
  end
end

function sb2_fieldEvent(e)
  if e.type == "collapsed" then animator.playSound("collapse") end
end
```

## Limits of this version

- Circles and rectangles only; shapes are fixed in the world (moving the
  owner does not move the field, call `configure`).
- Projectiles are tested on their master: server mastered projectiles
  (monsters, NPCs, weather, turrets) on the server, player projectiles on
  their client, which reports the hit to the server.
- Melee damage, beams and explosions that already exist inside are not
  stopped; tiles are not protected (that is `pilch_shieldgenerator` / F10).
- Liquids and atmosphere are not contained yet (`hold_liquids`,
  `hold_atmosphere`, see the design).
- Player ships (`ClientShipWorld`) are not excluded by the engine; the mod
  decides where generators can be placed.
