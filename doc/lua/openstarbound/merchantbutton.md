# Merchant window: mod button (sb2 F15)

The native merchant window (`MerchantPane`) can show one extra button defined by the merchant's interact data.
Clicking it closes the merchant window and opens a script pane for the same source entity, exactly like an
`InteractActionType::ScriptPane` interaction: `pane.sourceEntity()` is the merchant NPC or object, so the pane can
`world.sendEntityMessage(pane.sourceEntity(), ...)` to it. Without the key the window is unchanged.

## Interact data

Add `scriptPaneButton` next to the usual merchant fields (`items`, `buyFactor`, `sellFactor`, ...) in the data of the
`OpenMerchantInterface` interact action:

```json
{
  "config" : "/interface/windowconfig/merchant.config",
  "items" : [ ... ],
  "scriptPaneButton" : {
    "caption" : "Contracts",
    "pane" : "/interface/scripted/sb2_contracts/sb2_contracts.config",
    "count" : 2
  }
}
```

For a merchant NPC this is `self.tradingConfig`, which `interact` in `/npcs/bmain.lua` returns as
`{ "OpenMerchantInterface", self.tradingConfig }`; for a merchant object it is the object's `interactData`
(with `"interactAction" : "OpenMerchantInterface"`). A script can add or remove the key per
interaction, so the button appears only when there is something to show.

| Field | Type | Rule |
|---|---|---|
| `caption` | string | required, non-empty, at most 48 characters |
| `pane` | string | required, absolute asset path of a script pane config (same config an interact `ScriptPane` takes), must exist |
| `count` | integer | optional, 0 to 9999; when greater than 0 the button reads `caption (count)` |

Invalid data (wrong types, too long, missing asset, ...) shows no button and logs one warning per distinct message;
it never stops the merchant window from opening. If the pane fails to load when clicked, the error is logged and the
merchant window stays open.

## Layout

The button defaults to the merchant button images at `[119, 30]` (right of Buy / Sell, `zlevel` 2). A mod can
replace the whole widget config by patching `sb2ScriptPaneButtonLayout` (a normal button widget config) into
`/interface/windowconfig/merchant.config`; `callback` and `caption` are always set by the engine.
