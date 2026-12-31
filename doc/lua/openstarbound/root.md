# Root

The `root` table now contains extra asset bindings and bindings to return the tile variant that is used for material and matmods at any position.

---

#### `unsigned` root.materialVariant(`Vec2U` tilePosition, `String` layer, `unsigned` variants)

Returns the variant index starting from 0 for the material variant used at the specified **tilePosition**. **layer** must be either `"foreground"`, `"background"` or `"platform"`, and **variants** must be the amount of variants the material has, which you can use the vanilla `root.materialConfig` function to fetch.

#### `unsigned` root.modVariant(`Vec2U` tilePosition, `String` layer, `unsigned` variants)

Works like `root.materialVariant` but for matmods.

---

#### `String[]` root.assetsByExtension(`String` extension)

Returns an array containing all assets with the specified file extension.

By the way, here's a list of every file extension the game does Special Things™ for when loading assets.

<details><summary><b>File Extensions</b></summary>

- Items: `item`, `liqitem`, `matitem`, `miningtool`, `flashlight`, `wiretool`, `beamaxe`, `tillingtool`, `painttool`, `harvestingtool`, `head`, `chest`, `legs`, `back`, `currency`, `consumable`, `blueprint`, `inspectiontool`, `instrument`, `thrownitem`, `unlock`, `activeitem`, `augment`
- Materials: `material`, `matmod`
- Liquids: `liquid`
- NPCs: `npctype`
- Tenants: `tenant`
- Objects: `object`
- Vehicles: `vehicle`
- Monsters: `monstertype`, `monsterpart`, `monsterskill`, `monstercolors`
- Plants: `modularstem`, `modularfoliage`, `grass`, `bush`
- Projectiles: `projectile`
- Particles: `particle`
- Name Gen: `namesource`
- AI Missions: `aimission`
- Quests: `questtemplate`
- Radio Messages: `radiomessages`
- Spawn Types: `spawntypes`
- Species: `species`
- Stagehand: `stagehand`
- Behaviors: `nodes`, `behavior`
- Biomes: `biome`, `weather`
- Terrain: `terrain`
- Treasure: `treasurepools`, `treasurechests`
- Codex Entries: `codex`
- Collections: `collection`
- Statistics: `event`, `achievement`
- Status Effects: `statuseffect`
- Functions: `functions`, `2functions`, `configfunctions`
- Tech: `tech`
- Damage: `damage`
- Dances: `dance`
- Effect Sources: `effectsource`
- Command Macros: `macros`
- Recipes: `recipe`
</details>

---

#### `String` root.assetData(`String` path, [`bool` allowRemote])

Returns the raw data of an asset.

If `allowRemote` is true, allows reading the binary data of embedded assets.
    This is disallowed by default for security reasons in cases where an older script may `loadstring` this data, only enable this if you know what you are doing!

---

#### `String, Maybe<LuaTable>` root.assetOrigin(`String` path, [`bool` getPatches])

Returns the asset source path of an asset, or nil if the asset doesn't exist. If you specify getPatches as true then also returns the patches for the asset as an array, each element containing the source path and patch path in indexes 1 and 2 respectively.

---

#### `LuaTable` root.assetSourcePaths([`bool` withMetadata])

Without metadata: Returns an array with all the asset source paths.
With metadata: Returns a table, key/value being source path/metadata.

---

#### `Json` root.assetSourceMetadata(`String` path)

Returns the metadata of an asset source.

---

#### `Image` root.assetImage(`String` image)

Returns an image.

---

#### `Json` root.assetFrames(`String` imagePath)

Returns an array containing a `file` (the frames file used for the image) and `frames` (the frame data of the image).

---

#### `JsonArray` root.assetPatches(`String` asset)

Returns a list of asset sources which patch the specified asset and the paths to those patches.

---

#### `Json` root.getConfiguration(`String` key)

Gets a configuration value in `/storage/starbound.config`.

---

#### `Json` root.getConfigurationPath(`String` path)

Gets a configuration value in `/storage/starbound.config` by path.

*Both getters will error if you try to get `title`, as that can contain the player's saved server login.*

---

#### `Json` root.setConfiguration(`String` key, `Json` value)

Sets a configuration value in `/storage/starbound.config`.

---

#### `Json` root.setConfigurationPath(`String` path,  `Json` value)

Sets a configuration value in `/storage/starbound.config` by path.

*Both setters will error if you try to set `safeScripts`, as that can break Starbound's sandbox.*

---

### Mod storage

A mod can keep data between sessions with `root.getModStorage` and the functions next to it. This is a key/value store that is private to the mod and works with `safeScripts` on, so a mod does not need to turn the sandbox off to save its settings or progress.

- **Which mod:** by default the mod is the asset source (the pak or asset directory) that the calling script was loaded from, so two mods never overwrite each other's keys by accident. The functions only work in scripts loaded from assets, and error in code made with `loadstring`. Every function also takes an optional last argument, the `name` of another loaded mod, to use its storage instead. That is for mods that work together, for example one that patches or replaces the scripts of another and needs to read what they saved. It is not a sandbox: a mod can patch a script of another mod and so run as that mod anyway. Only mods that have a `name` in `_metadata` can be reached this way, and the call errors if no loaded mod has that name.
- **Name:** the storage is named after the `name` in the source's `_metadata`, or after its file name if it has none. If several loaded sources have the same name, the first in load order keeps it and the others are stored as `name (file name)`, so they never share data.
- **Where:** `/storage/modstorage/<name>.json`, one file per mod. Characters that are not letters, digits, `-` or `_` are written as `%XX` in the file name. It is plain JSON, so it can be read or edited by hand while the game is closed.
- **Values:** anything JSON can hold (`nil` is "not set"). Lua tables become JSON objects or arrays in the usual way, and the usual rules for JSON in Lua apply (a table with keys 1 to n is an array, any other table is an object, so an empty table is an object, use the global `jarray()` to store an empty array). Functions and other values JSON cannot hold make the call error.
- **Size:** at most 32 MiB of serialized data per mod by default (upstream OpenStarbound has a fixed 4 MiB). The limit is set in `starbound.config`, see below, and `root.modStorageLimit` / `root.modStorageUsage` tell a script where it stands. A `set` that would go over errors and changes nothing, in memory or on disk.
- **Saving:** changes are kept in memory and written about two seconds after the first change, and when the game exits, so setting a key every frame is cheap. A crash can lose the last two seconds of changes, use `root.flushModStorage` to write at once. A write goes to `<name>.json.new`, is synced, and then replaces `<name>.json`, so a crash mid-write leaves the old file whole (and the next start picks up a complete `.new` or `.tmp` left behind if the replace itself was interrupted). A write that fails is logged and tried again later, the change is not dropped. A file that cannot be read is renamed to `<name>.json.corrupt-<time>` and logged as an error, the mod then starts empty but the old data is never overwritten.

#### Size limit configuration (sb2 fork, F34)

Two keys in `starbound.config` (the client's, or the server's for a dedicated server), read once when mod storage is first used, so a change needs a restart:

```json
"sb2ModStorageLimitMiB" : 32,
"sb2ModStorageLimitOverridesMiB" : { "sb2_history" : 64 }
```

- `sb2ModStorageLimitMiB`: the limit of every mod, in MiB (fractions allowed). Missing means 32.
- `sb2ModStorageLimitOverridesMiB`: optional limits of single mods, by storage name (the `name` in `_metadata`).
- Values must be numbers above 0 and at most 1024. An invalid value is not ignored: every mod storage call then errors with the reason, until it is fixed.
- Lowering the limit never loses data: a file larger than the new limit loads whole, only sets that would not bring it back under the limit are refused (removing keys still works).

**Cost of large storage.** Everything a mod stores is held in memory. A `set` serializes the value it is given on the calling thread to count its size, so keep large data in many keys of moderate size (an event log as one key per day or per 1000 events, not one ever-growing array), then a set costs only its own key. The write to disk (serializing the whole mod plus the file write) runs on the mod storage thread, not the game or server thread; only a shallow copy of the mod's top-level object is taken under the lock. `root.flushModStorage` however does that work on the calling thread, so do not call it every tick with tens of MiB stored. The first access to a mod's storage in a session reads and parses its whole file on the calling thread, so touch it once early (in `init`, behind a loading screen) rather than in the middle of play.

Measured by `Sb2ModStorageLimitTest.WriteTiming` in `game_tests` (Windows, release build, NVMe; event-log-shaped data in ~200 KiB keys):

| stored | all sets (per key) | write (serialize + file, storage thread) | first load (of it parse) |
| --- | --- | --- | --- |
| 4 MiB | 73 ms (≤ 5 ms) | 72 ms | 268 ms (178 ms) |
| 16 MiB | 293 ms (≤ 5 ms) | 310 ms | 1050 ms (647 ms) |
| 32 MiB | 602 ms (≤ 6 ms) | 533 ms | 1879 ms (1276 ms) |

Writes taking over 250 ms are logged as a warning.
- **Scope:** the data is per mod and per machine. A server runs its own copy in its own storage directory. To keep data per character or per world, put the id in the key, for example `player.uniqueId() .. ".volume"` or `world.id() .. ".visited"`.

```lua
function init()
  -- 1 + the number of earlier sessions, kept across restarts
  local runs = (root.getModStorage("runs") or 0) + 1
  root.setModStorage("runs", runs)

  -- per character
  local key = player.uniqueId() .. ".settings"
  local settings = root.getModStorage(key) or {volume = 5}
  settings.volume = math.min(settings.volume + 1, 10)
  root.setModStorage(key, settings)

  -- another mod's storage, for example in a mod that replaces one of its scripts
  local theirs = root.getModStorage("progress", "OtherMod")
end
```

---

#### `Json` root.getModStorage(`String` key, `Maybe<String>` mod)

Returns the value stored under **key** in the calling mod's storage (or in that of the loaded mod named **mod**), or `nil` if there is none. The result is a copy, so changing a returned table does not change the stored value until it is passed to `root.setModStorage` again.

Errors if the script was not loaded from assets (when no **mod** is given), or if no loaded mod is named **mod**.

---

#### `void` root.setModStorage(`String` key, `Json` value, `Maybe<String>` mod)

Stores **value** under **key** in the calling mod's storage (or in that of the loaded mod named **mod**). Passing `nil` removes the key. Setting a value equal to the stored one does nothing, and the write to disk comes after a short delay, see above.

Errors, and leaves the storage as it was, if the mod's data would be larger than its limit afterwards (32 MiB unless configured, see above; the error names the mod, the limit and the bytes used), if the script was not loaded from assets (when no **mod** is given), or if no loaded mod is named **mod**.

---

#### `JsonArray` root.modStorageKeys(`Maybe<String>` mod)

Returns all keys in the calling mod's storage (or in that of the loaded mod named **mod**), in no particular order.

---

#### `void` root.clearModStorage(`Maybe<String>` mod)

Removes every key from the calling mod's storage (or from that of the loaded mod named **mod**).

---

#### `unsigned` root.modStorageLimit(`Maybe<String>` mod)

*sb2 fork (F34).* Returns the most serialized bytes the calling mod (or the loaded mod named **mod**) may store, from the configuration above. Not in upstream OpenStarbound, so a mod meant for both should check `root.modStorageLimit` exists and otherwise assume 4 MiB:

```lua
local limit = root.modStorageLimit and root.modStorageLimit() or 4 * 1024 * 1024
```

---

#### `unsigned` root.modStorageUsage(`Maybe<String>` mod)

*sb2 fork (F34).* Returns the serialized bytes the calling mod (or the loaded mod named **mod**) stores now, counted the same way as against the limit (each key's JSON value, plus the key and 4 bytes). The file on disk is about the same size. Cheap: the count is kept up to date by every set.

```lua
if root.modStorageUsage and root.modStorageUsage() > 0.9 * root.modStorageLimit() then
  -- trim the oldest entries before a set fails
end
```

---

#### `void` root.flushModStorage()

Writes all mod storage changes that are waiting for disk to disk now, instead of waiting for the delay. Use it right before something that could crash the game, or after a change that must not be lost. It does nothing when no change is waiting, so it is cheap to call.

Unlike the other functions it applies to the storage of every mod, not only the calling one.

---

#### `JsonArray` root.allRecipes(`Maybe<StringSet>` filter)

Returns all recipes.

Optionally apply a filter for recipe groups.

---

#### `String` root.itemFile(`String` itemName)

Returns the asset file path for the specified item.

---

#### `JsonObject` root.speciesConfig(`String` species)

Returns the config for the species.

---

#### `LuaTupleReturn<Json, JsonObject, JsonObject>` root.generateHumanoidIdentity(`String` species, `Maybe<uint64_t>` seed, `Maybe<String>` gender)

Generates a random humanoid identity for the given species. Optionally supply a seed and or predetermined gender.

Additionaly supplies a humanoidParameters object, as well as an object of the clothing that would be chosen with those choices

humanoidParameters will have the `choices` value set to an array of the indexes of the choices made.

---

#### `LuaTupleReturn<Json, JsonObject, JsonObject>` root.createHumanoid(`String` name, `String` speciesChoice, `size_t` genderChoice, `size_t` bodyColorChoice, `size_t` alty, `size_t` hairChoice, `size_t` heady, `size_t` shirtChoice, `size_t` shirtColor, `size_t` pantsChoice, `size_t` pantsColor, `size_t` personality, `LuaVariadic<LuaValue>` ext)

Generates a the identity for the given choices on the character creation screen for the given species.

Additionaly supplies a humanoidParameters object, as well as an object of the clothing that would be chosen with those choices

humanoidParameters will have the `choices` value set to an array of the indexes of the choices made.

Additional arguments **ext** are not used by the retail character creation, but will be passed to a species' character creation script if it is defined.

---

#### `JsonObject` root.effectConfig(`String` effect)

Returns the config for the status effect.

---

#### `Json` root.materialConfig(`MaterialId` materialId)

Returns a JSON object containing the `path` and base `config` for the specified material by its ID if it is a real material, or `nil` if it is a metamaterial or invalid.

---

#### `Json` root.modConfig(`ModId` modId)

Returns a JSON object containing the `path` and base `config` for the specified mod by its ID if it is a real mod, or `nil` if it is a metamod or invalid.

---

#### `Json` root.monsterConfig(`String` typeName)

Returns the base config for the monsterType.

---

#### `Json` root.biomeConfig(`String` typeName)

Returns a json object of the config, name, and path of the given biome.

---

#### `Json` root.treeFoliageConfig(`String` typeName)

Returns a json object of the config, and path for the given foliage.

---

#### `Json` root.treeStemConfig(`String` typeName)

Returns a json object of the config, and path for the given stem.
