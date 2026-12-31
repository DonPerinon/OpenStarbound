#include "StarSb2Strings.hpp"
#include "StarAssets.hpp"
#include "StarJsonPatch.hpp"
#include "StarRoot.hpp"

#include "gtest/gtest.h"

using namespace Star;

TEST(Sb2StringsTest, LookupFallsBackWhenKeyMissingOrNotString) {
  JsonObject table{{"rarity.common", "Bezne"}, {"broken", 5}};
  EXPECT_EQ(Sb2Strings::lookup(table, "rarity.common", "Common"), "Bezne");
  EXPECT_EQ(Sb2Strings::lookup(table, "rarity.rare", "Rare"), "Rare");
  EXPECT_EQ(Sb2Strings::lookup(table, "broken", "Fallback"), "Fallback");
  EXPECT_EQ(Sb2Strings::lookup({}, "anything", "Fallback"), "Fallback");
}

TEST(Sb2StringsTest, PatchOverrideIsApplied) {
  // The shipped English table, as loaded from the assets.
  auto assets = Root::singleton().assets();
  ASSERT_TRUE(assets->assetExists(Sb2Strings::AssetPath));
  JsonObject table = Sb2Strings::loadTable(*assets);
  EXPECT_EQ(Sb2Strings::lookup(table, "rarity.common", "x"), "Common");

  // What a translation mod ships as /sb2_strings.config.patch; the asset system applies it with jsonPatch.
  Json patch = Json::parseJson(
      "[{\"op\" : \"replace\", \"path\" : \"/rarity.common\", \"value\" : \"Bezne\"},"
      " {\"op\" : \"replace\", \"path\" : \"/tooltip.containerSlots\", \"value\" : \"Pojme <slots> predmetu\"}]");
  JsonObject patched = jsonPatch(table, patch.toArray()).toObject();

  EXPECT_EQ(Sb2Strings::lookup(patched, "rarity.common", "Common"), "Bezne");
  EXPECT_EQ(Sb2Strings::lookup(patched, "rarity.rare", "Rare"), "Rare");
  EXPECT_EQ(Sb2Strings::lookup(patched, "tooltip.containerSlots", "Holds <slots> Items").replaceTags(StringMap<String>{{"slots", "16"}}),
      "Pojme 16 predmetu");
}

TEST(Sb2StringsTest, GetUsesRootAssetsAndFallback) {
  Sb2Strings::invalidate();
  // Shipped English default (assets/opensb/sb2_strings.config) or, without it, the fallback: same text.
  EXPECT_EQ(Sb2Strings::get("rarity.legendary", "Legendary"), "Legendary");
  EXPECT_EQ(Sb2Strings::get("sb2.test.missingKey", "Fallback text"), "Fallback text");
  EXPECT_EQ(Sb2Strings::get("sb2.test.missingKey", "Holds <slots> Items", {{"slots", "16"}}), "Holds 16 Items");

  if (Root::singleton().assets()->assetExists(Sb2Strings::AssetPath)) {
    auto table = Sb2Strings::loadTable(*Root::singleton().assets());
    for (auto const& key : {"rarity.common", "rarity.uncommon", "rarity.rare", "rarity.legendary", "rarity.essential",
             "tooltip.oneHanded", "tooltip.twoHanded", "tooltip.containerSlots", "tooltip.noAugment"})
      EXPECT_TRUE(table.contains(key)) << key;
  }
}
