// sb2: F15, parsing of interactData.scriptPaneButton for the merchant window.
#include "StarSb2MerchantButton.hpp"

#include "gtest/gtest.h"

using namespace Star;

namespace {
  bool knownPane(String const& path) {
    return path == "/interface/scripted/sb2_contracts/sb2_contracts.config";
  }

  Maybe<Sb2MerchantButton::Button> parseButton(Json const& value, String* error) {
    return Sb2MerchantButton::parse(value, knownPane, error);
  }

  String const Pane = "/interface/scripted/sb2_contracts/sb2_contracts.config";
}

TEST(Sb2MerchantButtonTest, AbsentKeyGivesNoButtonAndNoError) {
  String error;
  EXPECT_FALSE(parseButton(Json(), &error));
  EXPECT_TRUE(error.empty());
}

TEST(Sb2MerchantButtonTest, ValidButton) {
  String error;
  auto button = parseButton(JsonObject{{"caption", "Contracts"}, {"pane", Pane}, {"count", 2}}, &error);
  ASSERT_TRUE(button);
  EXPECT_TRUE(error.empty());
  EXPECT_EQ(button->caption, "Contracts");
  EXPECT_EQ(button->pane, Pane);
  EXPECT_EQ(button->count, 2);
  EXPECT_EQ(Sb2MerchantButton::label(*button), "Contracts (2)");
}

TEST(Sb2MerchantButtonTest, CountOptionalAndZeroHidesNumber) {
  String error;
  auto button = parseButton(JsonObject{{"caption", "Zmluvy"}, {"pane", Pane}}, &error);
  ASSERT_TRUE(button);
  EXPECT_EQ(Sb2MerchantButton::label(*button), "Zmluvy");

  button = parseButton(JsonObject{{"caption", "Zmluvy"}, {"pane", Pane}, {"count", 0}}, &error);
  ASSERT_TRUE(button);
  EXPECT_EQ(Sb2MerchantButton::label(*button), "Zmluvy");

  // Integral float from Lua is accepted.
  button = parseButton(JsonObject{{"caption", "Zmluvy"}, {"pane", Pane}, {"count", 3.0}}, &error);
  ASSERT_TRUE(button);
  EXPECT_EQ(Sb2MerchantButton::label(*button), "Zmluvy (3)");
}

TEST(Sb2MerchantButtonTest, BadDataIsRejectedWithError) {
  List<Json> bad = {
    Json("Contracts"),
    JsonArray{"Contracts", Pane},
    JsonObject{{"pane", Pane}},
    JsonObject{{"caption", ""}, {"pane", Pane}},
    JsonObject{{"caption", "   "}, {"pane", Pane}},
    JsonObject{{"caption", 5}, {"pane", Pane}},
    JsonObject{{"caption", String((String::Char)'x', Sb2MerchantButton::MaxCaptionLength + 1)}, {"pane", Pane}},
    JsonObject{{"caption", "Contracts"}},
    JsonObject{{"caption", "Contracts"}, {"pane", 1}},
    JsonObject{{"caption", "Contracts"}, {"pane", "interface/scripted/sb2_contracts/sb2_contracts.config"}},
    JsonObject{{"caption", "Contracts"}, {"pane", "/interface/missing.config"}},
    JsonObject{{"caption", "Contracts"}, {"pane", "/" + String((String::Char)'a', Sb2MerchantButton::MaxPanePathLength)}},
    JsonObject{{"caption", "Contracts"}, {"pane", Pane}, {"count", -1}},
    JsonObject{{"caption", "Contracts"}, {"pane", Pane}, {"count", 1.5}},
    JsonObject{{"caption", "Contracts"}, {"pane", Pane}, {"count", "2"}},
    JsonObject{{"caption", "Contracts"}, {"pane", Pane}, {"count", Sb2MerchantButton::MaxCount + 1}},
    JsonObject{{"caption", "Contracts"}, {"pane", Pane}, {"count", 1e300}},
  };
  for (auto const& value : bad) {
    String error;
    EXPECT_FALSE(parseButton(value, &error)) << value.repr();
    EXPECT_FALSE(error.empty()) << value.repr();
  }
}

TEST(Sb2MerchantButtonTest, CaptionLengthCountsCharactersNotBytes) {
  // 48 two-byte UTF-8 characters are still within the limit.
  String caption;
  for (size_t i = 0; i < Sb2MerchantButton::MaxCaptionLength; ++i)
    caption += (String::Char)0x017E;
  String error;
  EXPECT_TRUE(parseButton(JsonObject{{"caption", caption}, {"pane", Pane}}, &error)) << error;
}

TEST(Sb2MerchantButtonTest, MissingPaneCheckRejects) {
  String error;
  EXPECT_FALSE(Sb2MerchantButton::parse(JsonObject{{"caption", "Contracts"}, {"pane", Pane}}, {}, &error));
  EXPECT_FALSE(error.empty());
}
