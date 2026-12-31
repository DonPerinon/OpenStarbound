#pragma once

#include "StarString.hpp"
#include "StarMaybe.hpp"
#include "StarMathCommon.hpp"

namespace Star {

// sb2: typed buy quantity in the native merchant window.
//
// The count box of MerchantPane ("tbCount", vanilla regex "x?\d{0,4}") shows "x5"
// when idle and plain digits while the player types. These helpers turn the box
// text into a count; they are free of widgets and assets so they can be unit
// tested (source/test/sb2_merchant_quantity_test.cpp). Internal, not a mod API.
namespace Sb2MerchantQuantity {
  size_t const MaxDigits = 4;

  // Parses "12" or "x12" (one optional leading 'x', then 1..MaxDigits ASCII
  // digits). Returns nothing for empty, "x" alone or anything else, so the
  // caller keeps its previous count while the box is being edited.
  inline Maybe<int> parse(String const& text) {
    std::string const& s = text.utf8();
    size_t i = 0;
    if (i < s.size() && s[i] == 'x')
      ++i;
    size_t digits = s.size() - i;
    if (digits == 0 || digits > MaxDigits)
      return {};
    int value = 0;
    for (; i < s.size(); ++i) {
      char c = s[i];
      if (c < '0' || c > '9')
        return {};
      value = value * 10 + (c - '0');
    }
    return value;
  }

  // Clamps a typed count to 1..maxCount, the range the spinner arrows cycle
  // through. maxCount below 1 (nothing affordable) still yields 1, the buy
  // button stays disabled by the total check in that case.
  inline int clampCount(int value, int maxCount) {
    return clamp<int>(value, 1, std::max(maxCount, 1));
  }
}

}
