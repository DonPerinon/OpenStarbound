# Hooks

OpenStarbound adds several new script contexts as well as Lua hooks for these contexts.

---

## Player

Some additional callbacks are added to generic player script contexts.

---

#### `void` postUpdate()

Invoked on update, after everything else on the player updates.

---

#### `void` refreshHumanoidParameters()

Invoked on humanoid parameters being refreshed.

---

## UniverseServer

UniverseServer script contexts can be created by adding them to `universe_server.config` under `scriptContexts`, functionally similar to generic player scripts.

---

#### `void` acceptConnection(`ConnectionId` clientId)

Invoked when a client connects to the server.

---

#### `void` doDisconnection(`ConnectionId` clientId)

Invoked when a client disconnects from the server.

---

#### `Json` overrideWarp(`Json` warpAction, `ConnectionId` clientId, `bool` deploy)

Invoked when a client warps anywhere.
If a value is returned, the warp is overridden:
    `worldId` specifies which world the client is overridden to warp to. If unspecified, defaults to the client's current world.
    `spawnTarget` specifies a spawn target.

---

#### `Json` chatMessage(`ConnectionId` clientId, `String` message, `String` sendMode, `JsonObject` data)

Invoked whenever a chat message is sent.
If a value is returned, the chat message is changed.
    `discard` discards the message entirely if true.
    `message` overwrites the text content of the message.
    `sendMode` changes the sending mode of the message.
        The send modes are `Broadcast`, `Local`, and `Party`.
    `data` overwrites the data content of the message.

---

## UniverseClient

UniverseClient script contexts can be created by adding them to `client.config` under `universeScriptContexts`, functionally similar to generic player scripts.

---

#### `void` clientCustomWorldLoaded(`String` name, `String` worldId)

Invoked when one of this client's custom worlds is loaded, if the server is new enough to notify this client.

---

#### `void` shipWorldLoaded(`String` worldId)

Invoked when this client's ship world is loaded, if the server is new enough to notify this client.

---

#### `void` serverWorldLoaded(`String` worldId)

Invoked when any world is loaded on the server, if the server is configured to notify this client.

---

#### `void` subWorldRejected(`ClientSubWorldId` subWorldId)

Invoked when a requested subworld is rejected.

---

## WorldServer

WorldServer script contexts can be created by adding them to `worldserver.config` under `scriptContexts`, functionally similar to generic player scripts.

---

#### `void` addClient(`ConnectionId` clientId, `bool` isLocal)

Invoked when a client or subworld enters the world.
Subworlds have the `ConnectionId` of their client + 16383.

---

#### `void` removeClient(`ConnectionId` clientId)

Invoked when a client or subworld leaves the world.

---

#### `void` entityDeath(`JsonObject` event)

*sb2 fork.* Invoked when a monster or npc on this world dies, i.e. it is removed because it should be destroyed (health ran out or its `shouldDie` returned true), not when it is unloaded with its sector. Delivered once per death on the next world update after the removal, outside entity iteration, so the handler may spawn entities or query the world; the dead entity is already gone. Nothing is computed when the world has no script contexts, and contexts without an `entityDeath` function are skipped.

**event** fields (missing values are `nil`):

- `entityId` – id of the dead entity
- `entityType` – `"monster"` or `"npc"`
- `typeName` – monster type or npc type
- `uniqueId` – unique id of the dead entity
- `position` – `Vec2F` position at death
- `worldId` – id of this world, e.g. `"CelestialWorld:..."`, `"InstanceWorld:..."`, `"ClientShipWorld:<uuid>"`
- `killerId` – entity that dealt the killing blow, or failing that the last entity that took health from it; projectiles report their owner, self damage and environmental damage do not count
- `killerType` – entity type name of the killer (e.g. `"player"`), if it is still on the world
- `killerUniqueId` – unique id of the killer if it is still on the world; for players this is the player uuid
- `damageSourceKind` – damage source kind of that hit

To forward deaths to a universe script context, call `universe.sendOwnUniverseMessage("myDeathMessage", event)` from the handler and register a handler for it in the universe context.

```lua
function entityDeath(event)
  if event.killerType == "player" then
    sb.logInfo("%s %s killed by player %s on %s", event.entityType, event.typeName, event.killerUniqueId, event.worldId)
  end
end
```

---

## WorldClient

WorldClient script contexts can be created by adding them to `client.config` under `worldScriptContexts`, `mainWorldScriptContexts`, and `subWorldScriptContexts`.
They are functionally similar to generic player scripts.

---

#### `void` preUninit()

Invoked when the world is unloading, prior to entities being removed.
