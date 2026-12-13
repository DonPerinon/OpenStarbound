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
