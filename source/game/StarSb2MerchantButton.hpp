#pragma once

#include "StarJson.hpp"
#include "StarString.hpp"
#include "StarMaybe.hpp"

#include <functional>

namespace Star {

// sb2: F15, a mod-defined button in the native merchant window.
//
// The merchant interact data may carry
//   "scriptPaneButton" : { "caption" : "Contracts", "pane" : "/interface/x/x.config", "count" : 2 }
// MerchantPane then shows one extra button "Contracts (2)" that opens a ScriptPane
// from "pane" with sourceEntityId = the merchant's source entity. Without the key the
// window is unchanged (vanilla).
//
// Parsing and validation are kept free of widgets and assets so they can be unit
// tested (source/test/sb2_merchant_button_test.cpp). Stable for mods: the JSON shape.
namespace Sb2MerchantButton {
  size_t const MaxCaptionLength = 48;
  size_t const MaxPanePathLength = 256;
  int64_t const MaxCount = 9999;

  struct Button {
    String caption;
    String pane;
    int64_t count = 0;
  };

  // Text shown on the button: the caption, plus " (count)" when count > 0.
  inline String label(Button const& button) {
    if (button.count > 0)
      return strf("{} ({})", button.caption, button.count);
    return button.caption;
  }

  // Parses interactData.scriptPaneButton (pass the value of the key, null if absent).
  // Absent / null: no button, no error. Bad data: no button and *error explains why
  // (the caller logs it). paneExists is asked only for a well-formed absolute path.
  inline Maybe<Button> parse(Json const& value, std::function<bool(String const&)> const& paneExists, String* error) {
    auto fail = [&](String const& message) -> Maybe<Button> {
      if (error)
        *error = message;
      return {};
    };

    if (value.isNull())
      return {};
    if (!value.isType(Json::Type::Object))
      return fail("scriptPaneButton must be an object { caption, pane, count }");

    Json caption = value.get("caption", Json());
    if (!caption.isType(Json::Type::String) || caption.toString().trim().empty())
      return fail("scriptPaneButton.caption must be a non-empty string");
    if (caption.toString().size() > MaxCaptionLength)
      return fail(strf("scriptPaneButton.caption is longer than {} characters", MaxCaptionLength));

    Json pane = value.get("pane", Json());
    if (!pane.isType(Json::Type::String) || pane.toString().empty())
      return fail("scriptPaneButton.pane must be a non-empty asset path string");
    String panePath = pane.toString();
    if (panePath.size() > MaxPanePathLength)
      return fail(strf("scriptPaneButton.pane is longer than {} characters", MaxPanePathLength));
    if (!panePath.beginsWith("/"))
      return fail(strf("scriptPaneButton.pane '{}' must be an absolute asset path", panePath));
    if (!paneExists || !paneExists(panePath))
      return fail(strf("scriptPaneButton.pane '{}' is not an existing asset", panePath));

    Button button;
    button.caption = caption.toString();
    button.pane = std::move(panePath);

    Json count = value.get("count", Json());
    if (!count.isNull()) {
      // Lua numbers may arrive as floats; accept them when integral.
      if (!count.isType(Json::Type::Int) && !count.isType(Json::Type::Float))
        return fail("scriptPaneButton.count must be a whole number");
      double n = count.toDouble();
      if (!(n >= 0 && n <= (double)MaxCount))
        return fail(strf("scriptPaneButton.count must be between 0 and {}", MaxCount));
      if (n != (double)(int64_t)n)
        return fail("scriptPaneButton.count must be a whole number");
      button.count = (int64_t)n;
    }

    return button;
  }
}

}
