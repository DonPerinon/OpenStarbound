#pragma once

#include "StarJson.hpp"
#include "StarThread.hpp"
#include "StarString.hpp"

namespace Star {

STAR_CLASS(ModStorage);

// Persistent key / value storage that is private to each mod.  Every mod gets
// its own json object stored in <storage>/modstorage/<mod>.json, and scripts
// can only reach the object of the mod their code comes from, so no file path
// is ever exposed to Lua and this is safe to offer with safeScripts on.
//
// Changes are kept in memory and written by a background thread a short time
// after the last change, and when this is destroyed, so frequent sets by a
// script cost no disk writes of their own.  Each write goes to a temporary
// file that then replaces the old one, so a crash mid-write never leaves a
// partial file.
class ModStorage : private Thread {
public:
  // sb2: the per-mod limit is configurable (F34).  This is the limit when the
  // configuration names none; it was a fixed 4 MiB before.
  static size_t constexpr DefaultMaxModDataSize = 32 * 1024 * 1024;
  // sb2: the limit upstream OpenStarbound has, kept for reference and tests.
  static size_t constexpr LegacyMaxModDataSize = 4 * 1024 * 1024;
  // sb2: no configuration can raise a limit above this, all of a mod's data is
  // held in memory and serialized as one string on every write.
  static size_t constexpr HardMaxModDataSize = 1024 * 1024 * 1024;
  // How long after a change the data is written to disk.
  static unsigned constexpr WriteDelayMillis = 2000;

  // sb2: the limits as read from the configuration (F34).
  struct Limits {
    size_t defaultLimit = DefaultMaxModDataSize;
    // Per mod id, overrides defaultLimit.
    StringMap<size_t> overrides;

    // Reads "sb2ModStorageLimitMiB" (a number of MiB) and
    // "sb2ModStorageLimitOverridesMiB" (an object of mod id -> MiB) from a
    // configuration object.  Missing keys keep the defaults; values that are
    // not positive numbers throw, so a typo is never silently ignored.
    static Limits fromConfig(Json const& limitMiB, Json const& overridesMiB);
  };

  ModStorage(String storageDirectory);
  ModStorage(String storageDirectory, Limits limits);
  ~ModStorage() override;

  Json get(String const& mod, String const& key);
  // Throws if the mod's data would grow beyond limit(mod), and then changes
  // nothing.
  void set(String const& mod, String const& key, Json const& value);
  JsonArray keys(String const& mod);
  void clear(String const& mod);

  // sb2: the most serialized bytes the given mod may store (F34).
  size_t limit(String const& mod) const;
  // sb2: the serialized bytes the given mod stores now, as counted against
  // limit(mod).  Loads the mod's file if it is not loaded yet.
  size_t usage(String const& mod);

  // Writes everything that changed to disk now.
  void flush();

private:
  struct ModData {
    JsonObject data;
    // Serialized size of each value, so a set only serializes the value that
    // changed and not the whole object to check the limit.
    StringMap<size_t> sizes;
    size_t totalSize = 0;
    bool dirty = false;
  };


  ModData& load(String const& mod);
  void run() override;
  void markDirty(ModData& mdata);
  void writeDirty();
  String filePath(String const& mod) const;

  Mutex m_mutex;
  Limits m_limits;
  ConditionVariable m_wake;
  String m_directory;
  StringMap<ModData> m_mods;
  bool m_stop = false;
  bool m_pending = false;
};

}
