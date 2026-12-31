#pragma once

#include "StarJson.hpp"
#include "StarString.hpp"

namespace Star {

STAR_CLASS(Assets);

// Translatable engine UI strings (sb2 fork).
//
// Player-visible English text that upstream hardcodes in C++ is looked up by
// key in the asset /sb2_strings.config (a JSON object key -> string). The
// engine ships the English defaults; mods translate by patching that file
// (/sb2_strings.config.patch, RFC 6902 "replace" ops). When the asset, the key
// or a string value is missing, the hardcoded fallback is returned, so without
// an override the output is identical to upstream.
//
// Only display text goes through here, never strings used for logic or
// serialization.
class Sb2Strings {
public:
  static char const* const AssetPath;

  // Stable API: the string for key from the loaded assets, else fallback.
  // Thread safe; the table is cached and reloaded when Root reloads assets.
  static String get(String const& key, String const& fallback);

  // Stable API: like get(), then replaces <tag> placeholders with tags
  // (String::replaceTags, unknown tags stay as written).
  static String get(String const& key, String const& fallback, StringMap<String> const& tags);

  // Internal: reads the string table from the given assets (patches applied).
  // Returns an empty table when the asset is missing or is not an object.
  static JsonObject loadTable(Assets const& assets);

  // Internal: the string value of key in table, else fallback.
  static String lookup(JsonObject const& table, String const& key, String const& fallback);

  // Internal: drops the cached table, the next get() reloads it.
  static void invalidate();
};

}
