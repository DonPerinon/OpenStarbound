# Merchant window: typed buy quantity (sb2)

The buy count of the native merchant window (`MerchantPane`, widget `tbCount` of
`/interface/windowconfig/merchant.config`) can be typed instead of only stepped with the arrows.
No asset or layout change: the vanilla text box and its regex `x?\d{0,4}` are kept.

| Action | Result |
|---|---|
| Click the count box (an item is selected) | The box empties; digits typed now replace the count |
| Type digits (up to 4) | The count and the total update on every key; a value above the maximum is clamped and the box shows the maximum |
| Type `0` | Treated as 1 (the box keeps `0` until focus leaves) |
| Enter | Confirms: drops focus, the box shows `xN`. It does not buy |
| Click elsewhere / arrows / leave the box empty | The box shows `xN` again; with nothing valid typed the previous count stays |
| Arrows | Unchanged: step 1..max and wrap, the box follows |

The maximum is the same as for the arrows: `maxSpinCount` (crafting default 1000), limited by how many the
player can afford. When nothing is affordable the typed count becomes 1 and the Buy button stays disabled
(the vanilla code clamped to 0 in that case).

The sell tab has no count (items are dropped into the sell grid), so it is unchanged.

Parsing and clamping are in `source/game/StarSb2MerchantQuantity.hpp`, tested by
`source/test/sb2_merchant_quantity_test.cpp` (core_tests). Engine-internal, not a mod API.
