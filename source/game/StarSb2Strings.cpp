#include "StarSb2Strings.hpp"
#include "StarAssets.hpp"
#include "StarListener.hpp"
#include "StarLogging.hpp"
#include "StarRoot.hpp"
#include "StarThread.hpp"

#include <atomic>

namespace Star {

char const* const Sb2Strings::AssetPath = "/sb2_strings.config";

namespace {
  struct Sb2StringsCache {
    Mutex mutex;
    // Identity of the Assets the table was read from; Root::reload() makes a new Assets.
    Assets const* assets = nullptr;
    bool loaded = false;
    JsonObject table;
    // Set by the Root reload listener (also fires on hot reload, same Assets object).
    std::atomic<bool> stale{false};
    Root* listenerRoot = nullptr;
    ListenerPtr listener;
  };

  Sb2StringsCache& cache() {
    static Sb2StringsCache s_cache;
    return s_cache;
  }
}

String Sb2Strings::get(String const& key, String const& fallback) {
  Root* root = Root::singletonPtr();
  if (!root)
    return fallback;

  AssetsConstPtr assets;
  try {
    assets = root->assets();
  } catch (std::exception const&) {
    return fallback;
  }
  if (!assets)
    return fallback;

  auto& c = cache();
  MutexLocker locker(c.mutex);

  if (c.listenerRoot != root) {
    c.listener = make_shared<CallbackListener>([]() { cache().stale = true; });
    root->registerReloadListener(c.listener);
    c.listenerRoot = root;
    c.loaded = false;
  }

  if (!c.loaded || c.stale.exchange(false) || c.assets != assets.get()) {
    c.table = loadTable(*assets);
    c.assets = assets.get();
    c.loaded = true;
  }

  return lookup(c.table, key, fallback);
}

String Sb2Strings::get(String const& key, String const& fallback, StringMap<String> const& tags) {
  return get(key, fallback).replaceTags(tags);
}

JsonObject Sb2Strings::loadTable(Assets const& assets) {
  if (!assets.assetExists(AssetPath))
    return {};

  try {
    Json table = assets.json(AssetPath);
    if (table.isType(Json::Type::Object))
      return table.toObject();
    Logger::error("Sb2Strings: {} is not a JSON object, using built-in English strings", AssetPath);
  } catch (std::exception const& e) {
    Logger::error("Sb2Strings: failed to load {}, using built-in English strings: {}", AssetPath, outputException(e, false));
  }
  return {};
}

String Sb2Strings::lookup(JsonObject const& table, String const& key, String const& fallback) {
  auto i = table.find(key);
  if (i == table.end() || !i->second.isType(Json::Type::String))
    return fallback;
  return i->second.toString();
}

void Sb2Strings::invalidate() {
  cache().stale = true;
}

}
