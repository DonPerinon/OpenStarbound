# Merchant

The merchant window is opened by the `OpenMerchantInterface` interact action, either from an
object's `interactAction` / `interactData` or from an `onInteraction` script returning
`{"OpenMerchantInterface", config}`. This page describes the price related fields of that
config. All fields are optional; a config without the OpenStarbound fields behaves exactly like
vanilla Starbound.

The config is plain JSON sent with the interact action, so these fields need no network protocol
or save format change. Clients without this change ignore them.

---

#### `float` buyFactor

Multiplier applied to every buy price. Defaults to `/merchant.config:defaultBuyFactor`. (Vanilla)

#### `float` sellFactor

Multiplier applied to the base price of items the player sells, for items without a
`sellPrices` entry. Defaults to `/merchant.config:defaultSellFactor`. (Vanilla)

---

#### `JsonArray` items

The items the merchant offers. Each entry is an object:

| Field | Type | Description |
|---|---|---|
| `item` | `ItemDescriptor` | The item (and stack count) sold by this entry. (Vanilla) |
| `price` | `int` | Base buy price of the whole entry. The displayed price is `ceil(price * buyFactor)`. Defaults to the item's own price (per unit price times the entry's count). (Vanilla) |
| `priceReason` | `String` | **OpenStarbound.** Text shown in the entry's tooltip, on its own line below the item description. Should already be localized; may contain `^color;` codes and `\n`. Only the tooltip shows it: the bought item does not carry it and stacks normally. Missing or empty means the tooltip is unchanged. |

The vanilla filter fields (`prerequisiteQuest`, `exclusiveQuests`, `prerequisiteShipLevel`,
`maxShipLevel`) are unchanged.

---

#### `JsonObject` sellPrices

**OpenStarbound.** Per item sell prices: `{ "<itemName>": <int> }`, keyed by the item name (not the
full descriptor, parameters are ignored).

- The value is the **final price per unit** paid to the player; `sellFactor` is **not** applied.
  A stack of `n` items sells for `n * value`.
- Items without an entry keep the vanilla price `round(itemPrice * count * sellFactor)`.
- Negative values are treated as `0`. Non-numeric values are ignored (a warning is logged) and
  the item falls back to the vanilla price. A `sellPrices` value that is not an object is ignored
  with a warning.

The `onSell` entity message still receives `{items = ..., total = ...}`, where `total` includes the
overrides.

---

#### Trade summaries: `player`

The summaries sent with the `onBuy` and `onSell` entity messages also carry the trading player:

```lua
-- onBuy
{item = <ItemDescriptor>, total = 160, player = {name = "Nova", uuid = "<32 hex chars>"}}
-- onSell
{items = {<ItemDescriptor>, ...}, total = 42, player = {name = "Nova", uuid = "<32 hex chars>"}}
```

`name` is the player's display name, `uuid` the player's UUID as a hex string. The existing keys
are unchanged, so scripts that ignore `player` keep working. Both messages are only sent when the
merchant pane was opened from an entity.

---

#### Example

Object `interactData` (or the config returned from `onInteraction`):

```json
{
  "config" : "/interface/windowconfig/merchant.config",
  "buyFactor" : 1.0,
  "sellFactor" : 0.2,
  "items" : [
    { "item" : "liquidwater" },
    { "item" : "titaniumbar", "price" : 16,
      "priceReason" : "^orange;+30% Apex blockade^reset;\n^green;-10% station specialization^reset;" }
  ],
  "sellPrices" : {
    "titaniumbar" : 6,
    "corefragment" : 20
  }
}
```

The same from Lua:

```lua
function onInteraction(args)
  return {"OpenMerchantInterface", {
    config = "/interface/windowconfig/merchant.config",
    buyFactor = 1.0,
    sellFactor = 0.2,
    items = {
      {item = "titaniumbar", price = 16, priceReason = "^orange;+30% Apex blockade^reset;"}
    },
    sellPrices = {titaniumbar = 6}
  }}
end
```

The price math lives in `MerchantPricing` (`source/frontend/StarMerchantInterface.hpp`) and is
covered by `source/test/merchant_price_test.cpp`.
