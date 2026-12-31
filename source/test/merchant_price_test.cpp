#include "StarMerchantInterface.hpp"
#include "StarItemDatabase.hpp"
#include "StarRoot.hpp"

#include "gtest/gtest.h"

using namespace Star;

TEST(MerchantPricingTest, BuyPriceVanilla) {
  // No "price" in the entry: item base price * buyFactor, rounded up.
  EXPECT_EQ(MerchantPricing::buyPrice(JsonObject{{"item", "liquidwater"}}, 10, 1.0f), 10u);
  EXPECT_EQ(MerchantPricing::buyPrice(JsonObject{{"item", "liquidwater"}}, 10, 1.25f), 13u);
  // Per-entry "price" overrides the base price, buyFactor still applies.
  EXPECT_EQ(MerchantPricing::buyPrice(JsonObject{{"item", "liquidwater"}, {"price", 4}}, 10, 1.0f), 4u);
  EXPECT_EQ(MerchantPricing::buyPrice(JsonObject{{"item", "corefragment"}, {"price", 64}}, 30, 1.5f), 96u);
  EXPECT_EQ(MerchantPricing::buyPrice(JsonObject{{"item", "corefragment"}, {"price", 0}}, 30, 1.0f), 0u);
}

TEST(MerchantPricingTest, SellPriceVanillaWithoutOverrides) {
  // Same as the old round(item->price() * sellFactor).
  EXPECT_EQ(MerchantPricing::sellPrice(Json(), "titaniumbar", 3, 36, 0.2f), 7);
  EXPECT_EQ(MerchantPricing::sellPrice(Json(), "titaniumbar", 1, 12, 0.2f), 2);
  EXPECT_EQ(MerchantPricing::sellPrice(JsonObject(), "titaniumbar", 1, 12, 0.2f), 2);
  // Overrides for other items do not change this one.
  EXPECT_EQ(MerchantPricing::sellPrice(JsonObject{{"corefragment", 50}}, "titaniumbar", 1, 12, 0.2f), 2);
}

TEST(MerchantPricingTest, SellPriceOverride) {
  Json sellPrices = JsonObject{{"titaniumbar", 5}, {"corefragment", 0}, {"liquidwater", -3}};
  // Final unit price times stack count, sellFactor is not applied.
  EXPECT_EQ(MerchantPricing::sellPrice(sellPrices, "titaniumbar", 1, 12, 0.2f), 5);
  EXPECT_EQ(MerchantPricing::sellPrice(sellPrices, "titaniumbar", 1000, 12000, 0.2f), 5000);
  EXPECT_EQ(MerchantPricing::sellPrice(sellPrices, "corefragment", 4, 120, 0.2f), 0);
  // Negative prices clamp to 0.
  EXPECT_EQ(MerchantPricing::sellPrice(sellPrices, "liquidwater", 2, 10, 0.2f), 0);
}

TEST(MerchantPricingTest, SellPriceOverrideInvalidFallsBack) {
  // Non-object sellPrices and non-numeric values fall back to vanilla.
  EXPECT_EQ(MerchantPricing::sellPrice(JsonArray{5}, "titaniumbar", 1, 12, 0.2f), 2);
  EXPECT_EQ(MerchantPricing::sellPrice(JsonObject{{"titaniumbar", "5"}}, "titaniumbar", 1, 12, 0.2f), 2);
  EXPECT_EQ(MerchantPricing::sellPrice(JsonObject{{"titaniumbar", Json()}}, "titaniumbar", 1, 12, 0.2f), 2);
  EXPECT_FALSE(MerchantPricing::sellPriceOverride(JsonObject{{"titaniumbar", true}}, "titaniumbar"));
  // Float values are accepted and truncated.
  EXPECT_EQ(MerchantPricing::sellPriceOverride(JsonObject{{"titaniumbar", 5.9}}, "titaniumbar"), Maybe<int64_t>(5));
}

TEST(MerchantPricingTest, PriceReason) {
  EXPECT_FALSE(MerchantPricing::priceReason(JsonObject{{"item", "liquidwater"}}));
  EXPECT_FALSE(MerchantPricing::priceReason(JsonObject{{"priceReason", ""}}));
  EXPECT_FALSE(MerchantPricing::priceReason(JsonObject{{"priceReason", 3}}));
  EXPECT_EQ(MerchantPricing::priceReason(JsonObject{{"priceReason", "^orange;+30% blockade^reset;"}}),
      Maybe<String>("^orange;+30% blockade^reset;"));

  EXPECT_EQ(MerchantPricing::describeWithReason("", "reason"), "reason");
  EXPECT_EQ(MerchantPricing::describeWithReason("A bar.", "reason"), "A bar.\nreason");
}

TEST(MerchantPricingTest, ItemOverloads) {
  auto itemDatabase = Root::singleton().itemDatabase();
  auto item = itemDatabase->itemShared(ItemDescriptor("perfectlygenericitem", 3));
  uint64_t stackPrice = item->price();
  float sellFactor = 0.2f;

  EXPECT_EQ(MerchantPricing::buyPrice(JsonObject{{"item", "perfectlygenericitem"}}, item, 1.0f), (unsigned)stackPrice);
  EXPECT_EQ(MerchantPricing::buyPrice(JsonObject{{"item", "perfectlygenericitem"}, {"price", 7}}, item, 2.0f), 14u);
  EXPECT_EQ(MerchantPricing::sellPrice(Json(), item, sellFactor), (int64_t)round(stackPrice * sellFactor));
  EXPECT_EQ(MerchantPricing::sellPrice(JsonObject{{"perfectlygenericitem", 11}}, item, sellFactor), 33);
}

// OpenStarbound sb2 F13: player object in the onBuy/onSell summary.
TEST(MerchantTradeReportTest, PlayerJson) {
  Json player = MerchantTradeReport::playerJson("Nova", "0123456789abcdef0123456789abcdef");
  ASSERT_TRUE(player.isType(Json::Type::Object));
  EXPECT_EQ(player.size(), 2u);
  EXPECT_EQ(player.getString("name"), "Nova");
  EXPECT_EQ(player.getString("uuid"), "0123456789abcdef0123456789abcdef");
  // Names are passed through unchanged, including an empty one.
  EXPECT_EQ(MerchantTradeReport::playerJson("", "00").getString("name"), "");
}
