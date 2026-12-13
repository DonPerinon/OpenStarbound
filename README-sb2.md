# sb2 engine (OpenStarbound fork for Starbound 2.0)

Fork `DonPerinon/OpenStarbound` of `OpenStarbound/OpenStarbound`, used by the Starbound 2.0 mod
(https://github.com/DonPerinon/starbound2.0, plan in `docs/engine-fork.md`). Build and release notes live on
the `sb2/build` branch; this file lists engine changes.

## Changes

Each change is additive: without the new config or script hook, vanilla and Frackin' Universe behave as in
upstream OpenStarbound. No network protocol or save format change unless stated.

| Row | Change | Files | Test | Docs |
|---|---|---|---|---|
| F11 | NPC boss health bar: `npc.setDamageBar(type)` / `npc.damageBar()`; `Npc::damageBar()` reads the networked, saved `damageBar` status property (`Default`/`None`/`Special`), so it can also be set in npc config `statusControllerSettings.statusProperties` | `source/game/StarNpc.cpp`, `source/game/interfaces/StarDamageBarEntity.{hpp,cpp}` | `source/test/sb2_entity_death_test.cpp` (`Sb2DamageBarTest`) | `doc/lua/openstarbound/npc.md` |
| F12 | World script hook `entityDeath(event)` when a monster or npc dies, with type, unique id, position, world id and killer (kill blow source, else last attacker; projectiles count as their owner) | `source/game/StarEntityDeathEvent.{hpp,cpp}`, `source/game/StarWorldServer.{hpp,cpp}` | `source/test/sb2_entity_death_test.cpp` (`Sb2EntityDeathTest`) | `doc/lua/openstarbound/hooks.md` (WorldServer) |

Tests: `ctest --preset windows-release` in `source/` runs `core_tests`; `game_tests` needs assets, run it as
`dist\game_tests.exe -bootconfig <sbinit.config with assetDirectories>`.
