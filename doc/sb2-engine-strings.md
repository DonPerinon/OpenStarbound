# sb2: translatable engine strings

Some player-visible English text is hardcoded in the C++ engine, so asset mods cannot translate it.
The sb2 fork routes these strings through a small helper and an asset table.

## Mechanism

- Asset: `/sb2_strings.config` (shipped in `assets/opensb/sb2_strings.config`), a JSON object `key -> string`
  with the English defaults.
- Engine: `Sb2Strings::get(key, fallback)` and `Sb2Strings::get(key, fallback, tags)`
  (`source/game/StarSb2Strings.{hpp,cpp}`). The table is read once per loaded `Assets` and cached; it is
  reloaded when Root reloads or hot-reloads assets. A missing asset, missing key or non-string value returns
  the hardcoded fallback, which is the upstream English text, so without an override the output is identical
  to upstream.
- Placeholders are `<tag>` (`String::replaceTags`), for example `Holds <slots> Items`. Translations must keep
  the same tags; an unknown tag is printed as written.
- Only display text goes through the helper. Strings used for logic or serialization stay as they are
  (`RarityNames` still parses item JSON; only the tooltip display path is translated).

## Translating from a mod

Patch the table with RFC 6902 `replace` operations in `/sb2_strings.config.patch` at the mod root:

```json
[
  { "op" : "replace", "path" : "/rarity.common", "value" : "Běžné" },
  { "op" : "replace", "path" : "/tooltip.containerSlots", "value" : "Pojme <slots> předmětů" }
]
```

On an engine without this change the patch targets a file that does not exist; the patch is then ignored by
the asset system (the mod still loads).

## Keys

| Key | English | Where |
|---|---|---|
| `rarity.common` | Common | `frontend/StarItemTooltip.cpp` (rarityLabel) |
| `rarity.uncommon` | Uncommon | same |
| `rarity.rare` | Rare | same |
| `rarity.legendary` | Legendary | same |
| `rarity.essential` | Essential | same |
| `tooltip.oneHanded` | 1-Handed | `frontend/StarItemTooltip.cpp` (handednessLabel) |
| `tooltip.twoHanded` | 2-Handed | same |
| `tooltip.containerSlots` | Holds `<slots>` Items | `frontend/StarItemTooltip.cpp` (container tooltip) |
| `tooltip.noAugment` | NO AUGMENT INSERTED | `frontend/StarItemTooltip.cpp` (EPP/augment slot) |
| `bookmark.newTitle` | NEW BOOKMARK | `frontend/StarBookmarkInterface.cpp` |
| `bookmark.editTitle` | EDIT BOOKMARK | same |
| `bookmark.playerShip` | Player Ship | `frontend/StarMainInterface.cpp` (planet name of a bookmark made on the ship; stored in the bookmark when created) |
| `codex.pageNumber` | `<page>` of `<pageCount>` | `frontend/StarCodexInterface.cpp` |
| `keybindings.unbound` | `<Unbound>` | `frontend/StarKeybindingsMenu.cpp` |
| `graphics.interfaceScaleAuto` | AUTO | `frontend/StarGraphicsMenu.cpp` |
| `mods.noAuthor` | No Author Set | `frontend/StarModsMenu.cpp` |
| `mods.noVersion` | No Version Set | same |
| `wire.subtitle` | Wire you looking at me like that? | `frontend/StarWireInterface.cpp` |
| `error.loadingPlayer` | Error loading player! | `client/StarClientApplication.cpp` (title screen error) |
| `error.joinConnect` | Join failed! Error connecting to '`<address>`' | same |
| `error.joinPeer` | Cannot join peer: `<error>` | same |
| `error.localServer` | Unable to start local server | same |
| `error.connectLocal` | Error connecting locally: `<error>` | same |
| `error.disconnected` | You were disconnected from the server for the following reason:\n`<reason>` | same |
| `error.connectionLost` | Client-server connection no longer valid! | same |

## Inventory of remaining hardcoded strings

Found by scanning `source/frontend`, `source/client` and `source/game` (upstream `83126b4`). Most UI text
already comes from `.config` assets and is out of scope.

| File:line (upstream) | String | Status |
|---|---|---|
| `frontend/StarItemTooltip.cpp:87` | rarity names via `RarityNames ... titleCase()` | translated (display only) |
| `frontend/StarItemTooltip.cpp:90,92` | 2-Handed / 1-Handed | translated |
| `frontend/StarItemTooltip.cpp:107` | Holds {} Items | translated |
| `frontend/StarItemTooltip.cpp:178` | NO AUGMENT INSERTED | translated |
| `frontend/StarItemTooltip.cpp:211,225` | `{:.1f}%`, `{}{:.2f}` stat values | numbers only, kept |
| `frontend/StarBookmarkInterface.cpp:41,44` | NEW BOOKMARK / EDIT BOOKMARK | translated |
| `frontend/StarMainInterface.cpp:482` | Player Ship | translated |
| `frontend/StarMainInterface.cpp:1085` | OpenStarbound - {} ({}) | product name and version, kept |
| `frontend/StarCodexInterface.cpp:129` | {} of {} | translated |
| `frontend/StarKeybindingsMenu.cpp:190` | unknown (unparseable stored binding) | kept, rare error path |
| `frontend/StarKeybindingsMenu.cpp:213` | `<Unbound>` | translated |
| `frontend/StarGraphicsMenu.cpp:204,226,237` | `{}x{}`, `{}x` | numbers only, kept |
| `frontend/StarGraphicsMenu.cpp:215` | AUTO | translated |
| `frontend/StarModsMenu.cpp:77,78` | No Author Set / No Version Set | translated |
| `frontend/StarWireInterface.cpp:38` | Wire you looking at me like that? | translated |
| `frontend/StarQuestInterface.cpp:123,358,381` | Objective | portrait key (logic), kept |
| `frontend/StarClientCommandProcessor.cpp` (many) | client `/command` replies (Debug HUD enabled, Total deaths, ...) | kept: admin/debug output, and chat command files are being changed on another branch |
| `client/StarClientApplication.cpp:737,767,777,806,812,1226,1228` | title screen error popups | translated |
| `client/StarClientApplication.cpp:787` | Internal error, no p2p networking service ... | kept, internal error |
| `client/StarClientApplication.cpp:988-1131` | Discord/Steam rich presence (In Main Menu, Player Ship, In World, ...) | kept: shown to other people outside the game |
| `game/StarUniverseClient.cpp:134-212` | Join failed! Expected ... / protocol version | kept: protocol diagnostics |
| `game/StarUniverseClient.cpp:325` | Exception caught handling incoming server packets, check log | kept: diagnostic |
| `game/StarUniverseClient.cpp:391` | Invited {} / Couldn't find anyone to invite named {} | kept: party invite command reply (command processor scope) |
| `game/StarUniverseServer.cpp:2172,2220` | OpenStarbound v{} or later is required / No such account ... | kept: server-side, sent in the server's language |
| `game/StarPlayer.cpp:306-309,2689` | This guy/gal seems to have nothing to say for himself/herself | kept: stored in the player save and compared as logic |
| `game/StarItemDatabase.cpp:546` | Reinstall the parent mod to return this item to normal | kept: stored in the fallback item's parameters |
| `game/StarQuests.cpp:780` | Quest Giver | kept: quest parameter data |
| `game/StarWorldClient.cpp`, `game/StarUniverseClient.cpp` RPC failures | Unknown entity, Message not handled by ... | kept: script-facing error values |
| `game/StarRootLoader.cpp:131-141` | command line help | kept: CLI |
