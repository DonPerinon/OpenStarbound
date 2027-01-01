# sb2 engine (fork OpenStarbound pre Starbound 2.0)

Fork `DonPerinon/openstarbound` z `OpenStarbound/OpenStarbound` (základ: commit `83126b4`, 2026-12-10).
Mod, ktorý ho používa: https://github.com/DonPerinon/starbound2.0 (plán forku: `docs/engine-fork.md`,
zadania: `docs/tasks/engine/`). Verzia forku: `scripts/sb2/version.txt`.

Hra (`packed.pak`) sa **nikdy** nedistribuuje: release obsahuje iba engine, každý si assety skopíruje
zo svojej kúpenej hry.

## Build na Windows

Overené 2026-12-12 na Windows 11 (x64).

| Nástroj | Verzia | Inštalácia |
|---|---|---|
| Visual Studio 2022 Build Tools, workload „Desktop development with C++“ | 17.14 (MSVC 14.44) | `winget install --id Microsoft.VisualStudio.2022.BuildTools -e --override "--wait --passive --norestart --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"` |
| LLVM (clang, preset `windows-release` kompiluje clangom) | 23.1.7 | `winget install --id LLVM.LLVM -e` |
| CMake (≥ 3.23) | 4.4.4 | `winget install --id Kitware.CMake -e` |
| Ninja | 1.x | `winget install --id Ninja-build.Ninja -e` |
| vcpkg | 2026-11-30 | `git clone https://github.com/microsoft/vcpkg C:\dev\vcpkg`, `C:\dev\vcpkg\bootstrap-vcpkg.bat -disableMetrics`, premenná `VCPKG_ROOT=C:\dev\vcpkg` |

Postup (v `cmd`, z koreňa repa):

```bat
git submodule update --init --recursive
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
set "PATH=C:\Program Files\LLVM\bin;C:\Program Files\CMake\bin;%PATH%"
cd source
cmake --preset=windows-release
cmake --build --preset=windows-release
cd ..
scripts\ci\windows\post_build.bat
```

Ninja musí byť v `PATH` (winget ho dáva do `%LOCALAPPDATA%\Microsoft\WinGet\Packages\Ninja-build.Ninja_...`).
Výstup je v `dist\`. Prvý build sťahuje a kompiluje knižnice cez vcpkg (dlhé), ďalšie sú inkrementálne.
Testy: `ctest --preset windows-release` v `source\`.

## Spustenie s FU a modom sb2

1. Do `dist\` patrí `sbinit.config` (kópia `scripts\windows\sbinit.config` alebo `scripts\ci\windows\sbinit.config`)
   a DLL z `lib\windows\` (robí `post_build.bat`).
2. Assety: skopíruj `packed.pak` z kúpenej hry (`...\Steam\steamapps\common\Starbound\assets\packed.pak`) do
   adresára `assets` podľa `assetDirectories` v `sbinit.config`. Pôvodnú hru nemeň, iba kopíruj.
3. Steam musí bežať: Workshop mody (Frackin' Universe) engine načíta cez Steam.
4. Mod sb2: z repa modu `python tools/local_dev.py install --starbound <priečinok s assets/ a mods/>`.
5. V `storage\starbound.log` over `Loading assets from: ... FrackinUniverse` a žiadne `[Error]` so `sb2`.

## Release

Lokálne (po `scripts\ci\windows\assemble.bat`):

```bat
python scripts\sb2\make_release.py --platform windows --client client_distribution --server server_distribution --out sb2-release
```

Vyrobí `sb2-engine-windows-<sha>.zip` s `client/`, `server/`, `sbinit.config` a `sb2-version.txt`.
Ak v podkladoch nájde `packed.pak`, skončí chybou. Testy: `python scripts/sb2/test_make_release.py`.

CI: GitHub Actions → workflow **Build** → *Run workflow* → zaškrtni **sb2_release** (a platformy).
Artefakty `sb2-engine-windows-<sha>` a `sb2-engine-linux-<sha>` (Linux iba pri zaškrtnutom „Linux (GCC)“).
Žiadne secrets, žiadne ďalšie joby.

## Čo bolo treba opraviť

Prvý lokálny build 2026-12-12 (Windows 11, preset `windows-release`, upstream `83126b4`): **kód ani build
skripty netrebalo meniť.** Konfigurácia s vcpkg (23 balíkov) trvala ~4,5 min, kompilácia 563 krokov ~3 min,
`ctest --preset windows-release` 1/1 (core_tests 198/198).

Prostredie, nie kód:

- **Ninja z winget nie je v `PATH`** v novom shelli; pridať priečinok
  `%LOCALAPPDATA%\Microsoft\WinGet\Packages\Ninja-build.Ninja_*` alebo spustiť build z novej konzoly.
- **Build spúšťať z prostredia MSVC** (`vcvars64.bat`), inak clang nenájde Windows SDK.
- **Smart App Control (Windows 11)** blokuje nepodpísané `SDL3.dll` a `game_tests.exe`
  (`0xc0e90002`, „Bad Image“). Výnimka v Defenderi nepomáha; treba Smart App Control vypnúť
  (nevratné) alebo build podpísať.
- Fork aj Steam Starbound majú Steam ID 211820: **nespúšťať naraz**, inak Steam odmietne Play.
- Spustiteľný priečinok mimo Steamu: `assets/` (kópia `packed.pak` + `opensb.pak` z
  `asset_packer -c scripts/packing.config assets/opensb`), `mods/`, `storage/`, `logs/`, `win/`
  (súbory z `scripts/ci/windows/files_client.txt`, `sbinit.config`, `steam_appid.txt` = 211820).
  Overené: hra beží s FU 6.5.8 z Workshopu a modmi sb2, test mod storage (Q1d) 6/6 PASS.

## Changes

Each change is additive: without the new config or script hook, vanilla and Frackin' Universe behave as in
upstream OpenStarbound. No network protocol or save format change unless stated.

| Row | Change | Files | Test | Docs |
|---|---|---|---|---|
| F11 | NPC boss health bar: `npc.setDamageBar(type)` / `npc.damageBar()`; `Npc::damageBar()` reads the networked, saved `damageBar` status property (`Default`/`None`/`Special`), so it can also be set in npc config `statusControllerSettings.statusProperties` | `source/game/StarNpc.cpp`, `source/game/interfaces/StarDamageBarEntity.{hpp,cpp}` | `source/test/sb2_entity_death_test.cpp` (`Sb2DamageBarTest`) | `doc/lua/openstarbound/npc.md` |
| F12 | World script hook `entityDeath(event)` when a monster or npc dies, with type, unique id, position, world id and killer (kill blow source, else last attacker; projectiles count as their owner) | `source/game/StarEntityDeathEvent.{hpp,cpp}`, `source/game/StarWorldServer.{hpp,cpp}` | `source/test/sb2_entity_death_test.cpp` (`Sb2EntityDeathTest`) | `doc/lua/openstarbound/hooks.md` (WorldServer) |
| F47 | Runtime world environment: `world.environmentParameters()`, `world.setEnvironmentStatusEffects(list)`, `world.setAirless(bool)`, `world.setWeatherFromBiome(biome)`, `world.resetEnvironment()`, `world.setCelestialFlag(name, value)`; edits a copy of the standard `VisitableWorldParameters` fields, sends `WorldParametersUpdatePacket`, rebuilds weather domains and sky, keeps the original in world metadata `sb2Environment`, mirrors effects, airless, weather pool, primary biome and `sb2_` flags into the celestial database (also after `setPlanetType`, F22). Off unless `/configs/sb2_environment.config` has `enabled: true`. Adds world metadata key `sb2Environment` (only on changed worlds) | `source/game/StarWorldEnvironment.{hpp,cpp}`, `source/game/StarWorldServer.{hpp,cpp}`, `source/game/StarWorldServerThread.{hpp,cpp}`, `source/game/StarUniverseServer.{hpp,cpp}`, `source/game/StarCelestialParameters.{hpp,cpp}`, `source/game/scripting/StarWorldLuaBindings.cpp`, `assets/opensb/configs/sb2_environment.config` | `source/test/sb2_world_environment_test.cpp` (`Sb2WorldEnvironmentTest`) | `doc/lua/openstarbound/worldenvironment.md` |
| F48 | Lazy world conversion: `world.queueConversion { id, area = "world"\|"surface"\|{x1,y1,x2,y2}, liquids = { from = to\|"none" }, materials = { from = to\|"none"\|{ liquid = x, background = y } }, mods = {...}, skip = {...}, protect = { {center, radius} } }`, `world.conversionStatus([id])`, `world.cancelConversion(id)`; loaded sectors converted within a per tick budget (`tiles_per_tick` 4096 / `ms_per_tick` 1.0, fidelity `conversionTilesPerTick` / `conversionMsPerTick`), unloaded sectors on load, a per job sector bitset so a sector is never converted twice; player built tiles (`ConstructionDungeonId`), protected dungeons, rooted tiles and protect circles are skipped; replication through the normal tile updates. F21 change: with it enabled `reapplyBiome` keeps player built tiles and protected dungeons. Off unless `/configs/sb2_world_conversion.config` has `enabled: true`. Adds world metadata key `sb2Conversion` (`version: 1`, only on worlds that had a job; unknown version refuses to load) | `source/game/StarWorldConversion.{hpp,cpp}`, `source/game/StarWorldServer.{hpp,cpp}`, `source/game/StarWorldGeneration.cpp`, `source/game/scripting/StarWorldLuaBindings.cpp`, `assets/opensb/configs/sb2_world_conversion.config` | `source/test/sb2_world_conversion_test.cpp` (`Sb2WorldConversionTest`) | `doc/lua/openstarbound/worldconversion.md` |
| F66 | World file backup and restore: `world.backupWorld(tag)` / `universe.backupWorld(worldId, tag)` -> handle (a loaded world is synced on its thread, then its `.world` file is copied on a background thread while the world defers its commits; an unloaded world is copied as it is), `backupStatus(handle)` -> `"pending"` \| `"done", path` \| `"failed", error`, `universe.listWorldBackups([worldId])`, `universe.restoreWorldBackup(worldId, file)` (only while the world is not loaded, else `nil, "loaded"`; old file kept as `*.pre_restore`), `universe.deleteWorldBackup(file)`, admin `/sb2backup`. Backups in `<storage>/sb2_backups/<worldKey>.<tag>.<timeMs>.world`, validated (reopened as a world database) before the rename from `.partial`; retention `keep_per_world` 5 and `max_total_mb` 1024 in `/configs/sb2_world_backup.config`. Never restores by itself. No save format or protocol change | `source/game/StarWorldBackup.{hpp,cpp}`, `source/game/StarWorldStorage.{hpp,cpp}`, `source/game/StarWorldServer.{hpp,cpp}`, `source/game/StarUniverseServer.{hpp,cpp}`, `source/game/StarCommandProcessor.{hpp,cpp}`, `source/game/scripting/StarWorldLuaBindings.cpp`, `source/game/scripting/StarUniverseServerLuaBindings.cpp`, `assets/opensb/configs/sb2_world_backup.config`, `assets/opensb/help.config.patch` | `source/test/sb2_world_backup_test.cpp` (`Sb2WorldBackup`) | `doc/lua/openstarbound/worldbackup.md` |
| F68 | Dungeon sites: `world.dungeonSites()` -> `[{ name, dungeonId, anchor = {x, y}, bounds = {x0, y0, x1, y1}, protected, source = "recorded"\|"legacy", origin, legacy, nameGuess, complete }]` sorted by id, `world.dungeonSite(id)`, `world.dungeonSiteAt(pos)` (server world scripts, read only). Recorded when a dungeon is placed (world template dungeons, `placeDungeon`/`tryPlaceDungeon` with an id, `enqueuePlacement` with an id); bounds are the union of the generator part boxes, inclusive, `x0` wrapped, `x1` may pass the seam. Adds world metadata key `sb2DungeonSites` (`v: 1`, always written; unknown version refuses to load). Worlds saved before F68 are `legacy`: each sector is scanned once per session when it loads and grows approximate sites (no anchor, name guessed from the template order) | `source/game/StarDungeonSites.{hpp,cpp}`, `source/game/StarWorldServer.{hpp,cpp}`, `source/game/StarWorldGeneration.cpp`, `source/game/scripting/StarWorldLuaBindings.cpp` | `source/test/sb2_dungeon_sites_test.cpp` (`Sb2DungeonSites`) | `doc/lua/openstarbound/dungeonsites.md` |

Tests: `ctest --preset windows-release` in `source/` runs `core_tests`; `game_tests` needs assets, run it as
`dist\game_tests.exe -bootconfig <sbinit.config with assetDirectories>`.
