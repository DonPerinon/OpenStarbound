// sb2: typed buy quantity in the merchant window (StarSb2MerchantQuantity.hpp).
#include "StarSb2MerchantQuantity.hpp"

#include "gtest/gtest.h"

using namespace Star;

TEST(Sb2MerchantQuantityTest, ParsesDigitsWithOptionalX) {
  EXPECT_EQ(Sb2MerchantQuantity::parse("12"), Maybe<int>(12));
  EXPECT_EQ(Sb2MerchantQuantity::parse("x12"), Maybe<int>(12));
  EXPECT_EQ(Sb2MerchantQuantity::parse("0"), Maybe<int>(0));
  EXPECT_EQ(Sb2MerchantQuantity::parse("007"), Maybe<int>(7));
  EXPECT_EQ(Sb2MerchantQuantity::parse("9999"), Maybe<int>(9999));
}

TEST(Sb2MerchantQuantityTest, RejectsEmptyAndInvalid) {
  EXPECT_FALSE(Sb2MerchantQuantity::parse(""));
  EXPECT_FALSE(Sb2MerchantQuantity::parse("x"));
  EXPECT_FALSE(Sb2MerchantQuantity::parse("12345"));
  EXPECT_FALSE(Sb2MerchantQuantity::parse("1x"));
  EXPECT_FALSE(Sb2MerchantQuantity::parse("xx1"));
  EXPECT_FALSE(Sb2MerchantQuantity::parse("-1"));
  EXPECT_FALSE(Sb2MerchantQuantity::parse(" 1"));
  EXPECT_FALSE(Sb2MerchantQuantity::parse("1.5"));
}

TEST(Sb2MerchantQuantityTest, ClampsToSpinnerRange) {
  EXPECT_EQ(Sb2MerchantQuantity::clampCount(5, 10), 5);
  EXPECT_EQ(Sb2MerchantQuantity::clampCount(50, 10), 10);
  EXPECT_EQ(Sb2MerchantQuantity::clampCount(0, 10), 1);
  EXPECT_EQ(Sb2MerchantQuantity::clampCount(9999, 1000), 1000);
  // nothing affordable: still 1, never 0 or negative
  EXPECT_EQ(Sb2MerchantQuantity::clampCount(7, 0), 1);
  EXPECT_EQ(Sb2MerchantQuantity::clampCount(0, 0), 1);
}
