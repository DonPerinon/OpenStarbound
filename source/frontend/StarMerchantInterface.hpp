#pragma once

#include "StarWorldClient.hpp"
#include "StarPane.hpp"
#include "StarItem.hpp"
#include "StarJson.hpp"
#include "StarSb2MerchantButton.hpp"

namespace Star {

STAR_CLASS(WorldClient);
STAR_CLASS(ItemBag);
STAR_CLASS(ItemGridWidget);
STAR_CLASS(ListWidget);
STAR_CLASS(TextBoxWidget);
STAR_CLASS(ButtonWidget);
STAR_CLASS(LabelWidget);
STAR_CLASS(TabSetWidget);

STAR_CLASS(MerchantPane);

// Pure price math of the merchant window, kept free of widgets so it can be
// unit tested (source/test/merchant_price_test.cpp).
//
// Interact config fields (all optional, see doc/lua/openstarbound/merchant.md):
//   items[].price        base buy price of the entry, multiplied by buyFactor (vanilla)
//   items[].priceReason  text appended to the entry's tooltip description (OpenStarbound)
//   sellPrices           { "<itemName>": <int> } final sell price per unit, sellFactor
//                        is not applied (OpenStarbound)
// Without the OpenStarbound fields every function returns the vanilla result.
namespace MerchantPricing {
  // Buy price of one items[] entry (the whole entry stack), vanilla formula:
  // ceil(itemConfig.price (default: defaultPrice) * buyFactor).
  inline unsigned buyPrice(Json const& itemConfig, uint64_t defaultPrice, float buyFactor) {
    return ceil(itemConfig.getInt("price", defaultPrice) * buyFactor);
  }

  inline unsigned buyPrice(Json const& itemConfig, ItemConstPtr const& item, float buyFactor) {
    return buyPrice(itemConfig, item->price(), buyFactor);
  }

  // Per-unit sell price override for itemName, if sellPrices holds a valid one.
  // Non-object sellPrices, missing keys and non-numeric values yield nothing;
  // negative values are clamped to 0.
  inline Maybe<int64_t> sellPriceOverride(Json const& sellPrices, String const& itemName) {
    if (!sellPrices.isType(Json::Type::Object))
      return {};
    auto value = sellPrices.get(itemName, Json());
    if (!value.canConvert(Json::Type::Int))
      return {};
    return max<int64_t>(0, value.toInt());
  }

  // Sell value of a stack: count * sellPrices[itemName] when an override exists,
  // otherwise the vanilla round(defaultStackPrice * sellFactor).
  inline int64_t sellPrice(Json const& sellPrices, String const& itemName, uint64_t count, uint64_t defaultStackPrice, float sellFactor) {
    if (auto unitPrice = sellPriceOverride(sellPrices, itemName))
      return *unitPrice * (int64_t)count;
    return (int64_t)round(defaultStackPrice * sellFactor);
  }

  inline int64_t sellPrice(Json const& sellPrices, ItemConstPtr const& item, float sellFactor) {
    return sellPrice(sellPrices, item->name(), item->count(), item->price(), sellFactor);
  }

  // items[].priceReason, if present and a non-empty string.
  inline Maybe<String> priceReason(Json const& itemConfig) {
    auto reason = itemConfig.get("priceReason", Json());
    if (!reason.isType(Json::Type::String) || reason.toString().empty())
      return {};
    return reason.toString();
  }

  // Tooltip description with the price reason on its own line(s) below it.
  inline String describeWithReason(String const& description, String const& reason) {
    if (description.empty())
      return reason;
    return description + "\n" + reason;
  }
}

// OpenStarbound sb2 F13: who traded. Added as "player" to the onBuy/onSell
// summary so merchant scripts can attribute a trade to a player.
namespace MerchantTradeReport {
  inline Json playerJson(String const& name, String const& uuidHex) {
    return JsonObject{{"name", name}, {"uuid", uuidHex}};
  }
}

class MerchantPane : public Pane {
public:
  MerchantPane(WorldClientPtr worldClient, PlayerPtr player, Json const& settings, EntityId sourceEntityId = NullEntityId);

  void displayed() override;
  void dismissed() override;
  PanePtr createTooltip(Vec2I const& screenPosition) override;

  EntityId sourceEntityId() const;

  ItemPtr addItems(ItemPtr const& items);

  // sb2: F15, opens the pane of interactData.scriptPaneButton for the source entity.
  // Set by MainInterface; without it the button logs a warning and does nothing.
  typedef std::function<void(String const& panePath, EntityId sourceEntityId)> ScriptPaneOpener;
  void setScriptPaneOpener(ScriptPaneOpener opener);

protected:
  void update(float dt) override;

private:
  void swapSlot();

  void buildItemList();
  void setupWidget(WidgetPtr const& widget, Json const& itemConfig);
  void updateSelection();
  int itemPrice();
  void updateBuyTotal();
  void buy();

  void updateSellTotal();
  void sell();

  int maxBuyCount();
  void countChanged();
  void countTextChanged();

  WorldClientPtr m_worldClient;
  PlayerPtr m_player;
  EntityId m_sourceEntityId;
  Json m_settings;

  GameTimer m_refreshTimer;

  JsonArray m_itemList;
  size_t m_selectedIndex;
  ItemPtr m_selectedItem;

  float m_buyFactor;
  int m_buyTotal;
  float m_sellFactor;
  Json m_sellPrices;
  int m_sellTotal;

  TabSetWidgetPtr m_tabSet;
  ListWidgetPtr m_itemGuiList;
  TextBoxWidgetPtr m_countTextBox;
  bool m_countHadFocus; // sb2: typed quantity, focus edge of tbCount
  LabelWidgetPtr m_buyTotalLabel;
  ButtonWidgetPtr m_buyButton;
  LabelWidgetPtr m_sellTotalLabel;
  ButtonWidgetPtr m_sellButton;

  ItemGridWidgetPtr m_itemGrid;
  ItemBagPtr m_itemBag;

  int m_buyCount;
  int m_maxBuyCount;

  // sb2: F15
  void openScriptPaneButton();
  Maybe<Sb2MerchantButton::Button> m_scriptPaneButton;
  ScriptPaneOpener m_scriptPaneOpener;
};

}
