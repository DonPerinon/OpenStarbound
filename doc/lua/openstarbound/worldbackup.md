# World file backups (sb2 F66)

sb2 fork addition. Server scripts (and admins) can copy a world's storage file
into a backup folder before a risky change and put it back later. Used by the
sb2 mod before a fight on a real station or planet (`docs/station-assault.md`
3.7.3, `docs/planet-conquest.md`); terraforming (F21) will use it too.

Nothing is ever restored automatically. Restoring is a deliberate host or
admin action and only works while the world is not loaded.

## Where backups go

`<storage>/sb2_backups/<worldKey>.<tag>.<timeMs>.world`

- `worldKey` is the world file name without `.world`, reduced to `[a-z0-9_-]`
  (celestial worlds `x_y_z_planet_satellite`, persistent instance worlds
  `unique-<instance>[-<uuid>][-<level>]`, custom worlds `custom_<name>`).
- `tag` is the caller's label reduced to `[a-z0-9_-]`, at most 32 characters
  (`"Útok #7"` becomes `__tok__7`); a tag with no letter or digit is refused.
- `timeMs` is milliseconds since the epoch.

Only `.world` files can be backed up: ship worlds and temporary instance worlds
have none (they fail with a clear error).

## Consistency and cost

A world database changes its file only when it commits. `backupWorld`:

1. syncs the world on its own thread (the same write the periodic save does);
2. starts a background thread that copies the file while the world **defers
   its commits** (it keeps syncing sectors into memory; at most
   `max_hold_seconds`);
3. writes `<name>.world.partial`, fsyncs it, reopens it as a world database
   (header, metadata record, record count) and only then renames it to
   `<name>.world`;
4. applies retention (below).

If the world commits anyway during the copy (it was unloaded, or the hold
timed out) the copy is thrown away and the job fails. Any failure (disk full,
permissions, a broken source file) removes the partial file: a file named
`*.world` in the backup folder is always a complete, readable world.

Measured on the author's machine (NVMe, release build, `Sb2WorldBackup.CopySpeed`):
a 4 MB world takes about 30 ms in the background, a 50 MB world about
110-140 ms; the caller's thread spends about 7 ms in `backupWorld` after the
sync, and the world's commits wait only while the copy runs.

## Lua API

### world (server world scripts)

```lua
local handle, err = world.backupWorld(tag)   -- handle (number) or nil, error
local state, detail = world.backupStatus(handle)
-- "pending", nil | "done", path | "failed", error | nil, "unknown backup handle"
```

`backupWorld` needs build permission (like the F47 setters); stagehands and
other server entities have it.

### universe (universe server scripts)

```lua
universe.backupWorld(worldId, tag)        -- handle | nil, error
universe.backupStatus(handle)             -- as world.backupStatus
universe.listWorldBackups([worldId])      -- { { path, file, worldKey, tag, time, timeMs, bytes }, ... } newest first
universe.restoreWorldBackup(worldId, file)-- true, preRestorePath ("" if there was no file) | nil, error
universe.deleteWorldBackup(file)          -- true | nil, error
```

- `worldId` is a printed world id (`CelestialWorld:...`, `InstanceWorld:...`,
  `CustomWorld:...`). A loaded world is backed up through its thread; an
  unloaded one is copied directly; a world that is still loading fails with
  "still loading, try again".
- `file` is a backup file name or its full path; anything outside the backup
  folder or not named like a backup is refused.
- `restoreWorldBackup` refuses with exactly `"loaded"` while the world is
  loaded or loading (the universe keeps it locked for the restore, so it
  cannot start loading meanwhile), refuses a backup of another world, and
  refuses while a backup of the same world is copying. The backup is
  validated, copied next to the world file, validated again, then the current
  world file is renamed to `<world file>.<timeMs>.pre_restore` (nothing is
  deleted) and the copy takes its place. The backup itself is kept.
- `listWorldBackups` with an unknown or file-less world returns `{}`.

Errors are returned, never thrown into Lua.

## Admin command

```
/sb2backup list [worldId|here]
/sb2backup save [worldId|here] [tag]
/sb2backup status <handle>
/sb2backup restore <worldId> <file>
/sb2backup delete <file>
```

`here` is the world the admin stands on. `restore` of the world you are on
answers "loaded": leave it (and wait until the server unloads it) first.

## Configuration

`/configs/sb2_world_backup.config` (on by default):

| Key | Default | Meaning |
|---|---|---|
| `enabled` | `true` | `false` refuses new backups (list, restore and delete still work) |
| `keep_per_world` | 5 | after each backup, older backups of the same world beyond this are deleted |
| `max_total_mb` | 1024 | then the oldest backups of any world are deleted until the total fits; the new backup is never deleted (a warning is logged if it alone is bigger) |
| `max_hold_seconds` | 60 | longest a world defers its commits for one copy |
| `copy_chunk_kb` | 1024 | copy buffer |

## Logging

Every start, completion (with time and size), retention deletion, restore and
deletion is an `info` line prefixed `WorldBackup:`; refusals and failed jobs
are `warn`; a failed restore is `error`.
