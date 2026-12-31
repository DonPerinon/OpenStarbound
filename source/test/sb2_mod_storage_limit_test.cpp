// sb2: F34, tests for the configurable per-mod storage limit, the usage query
// and the atomic write of ModStorage.  See doc/lua/openstarbound/root.md.

#include "StarModStorage.hpp"
#include "StarFile.hpp"
#include "StarTime.hpp"

#include "gtest/gtest.h"
#include "gtest/gtest-spi.h"

#include <iostream>

using namespace Star;

static size_t const MiB = 1024 * 1024;

// The game test environment turns every logged error into a test failure, so
// calls that must log one go through EXPECT_NONFATAL_FAILURE, which only
// takes statics.
static ModStorage* s_storage = nullptr;

static ModStorage::Limits limitsOf(size_t defaultLimit) {
  ModStorage::Limits limits;
  limits.defaultLimit = defaultLimit;
  return limits;
}

// What one key costs against the limit: its value, the key and separators.
static size_t entrySize(String const& key, Json const& value) {
  return value.repr().utf8Size() + key.utf8Size() + 4;
}

TEST(Sb2ModStorageLimitTest, ConfigDefaults) {
  auto limits = ModStorage::Limits::fromConfig(Json(), Json());
  EXPECT_EQ(limits.defaultLimit, 32 * MiB);
  EXPECT_EQ(limits.defaultLimit, ModStorage::DefaultMaxModDataSize);
  EXPECT_TRUE(limits.overrides.empty());

  auto dir = File::temporaryDirectory();
  {
    ModStorage storage(File::relativeTo(dir, "modstorage"));
    EXPECT_EQ(storage.limit("anything"), ModStorage::DefaultMaxModDataSize);
  }
  File::removeDirectoryRecursive(dir);
}

TEST(Sb2ModStorageLimitTest, ConfigValuesAndOverrides) {
  auto limits = ModStorage::Limits::fromConfig(Json(8), JsonObject{{"big", 64}, {"half", 0.5}});
  EXPECT_EQ(limits.defaultLimit, 8 * MiB);
  EXPECT_EQ(limits.overrides.value("big"), 64 * MiB);
  EXPECT_EQ(limits.overrides.value("half"), MiB / 2);

  auto dir = File::temporaryDirectory();
  {
    ModStorage storage(File::relativeTo(dir, "modstorage"), limits);
    EXPECT_EQ(storage.limit("other"), 8 * MiB);
    EXPECT_EQ(storage.limit("big"), 64 * MiB);
    EXPECT_EQ(storage.limit("half"), MiB / 2);
  }
  File::removeDirectoryRecursive(dir);

  // Overrides alone keep the default.
  EXPECT_EQ(ModStorage::Limits::fromConfig(Json(), JsonObject{{"x", 1}}).defaultLimit, ModStorage::DefaultMaxModDataSize);
}

TEST(Sb2ModStorageLimitTest, ConfigRejectsInvalidValues) {
  // Never silently fall back: a typo in the configuration is an error.
  EXPECT_THROW(ModStorage::Limits::fromConfig(Json("8"), Json()), JsonException);
  EXPECT_THROW(ModStorage::Limits::fromConfig(Json(0), Json()), JsonException);
  EXPECT_THROW(ModStorage::Limits::fromConfig(Json(-1), Json()), JsonException);
  EXPECT_THROW(ModStorage::Limits::fromConfig(Json(true), Json()), JsonException);
  EXPECT_THROW(ModStorage::Limits::fromConfig(Json(4096), Json()), JsonException);
  EXPECT_THROW(ModStorage::Limits::fromConfig(Json(), Json(5)), JsonException);
  EXPECT_THROW(ModStorage::Limits::fromConfig(Json(), JsonObject{{"m", "big"}}), JsonException);
  EXPECT_THROW(ModStorage::Limits::fromConfig(Json(), JsonObject{{"m", 0}}), JsonException);
  // The hard maximum itself is allowed.
  EXPECT_EQ(ModStorage::Limits::fromConfig(Json(1024), Json()).defaultLimit, ModStorage::HardMaxModDataSize);
}

TEST(Sb2ModStorageLimitTest, DefaultAllowsMoreThanLegacy) {
  auto dir = File::temporaryDirectory();
  String path = File::relativeTo(dir, "modstorage");
  {
    ModStorage storage(path);
    // What the mod measured as refused before (4200 KB) now fits.
    storage.set("sb2", "events", String('x', 4200 * 1024));
    storage.set("sb2", "more", String('y', 6 * MiB));
    EXPECT_GT(storage.usage("sb2"), ModStorage::LegacyMaxModDataSize);
  }
  {
    // And a file over the legacy limit loads again.
    ModStorage storage(path);
    EXPECT_EQ(storage.get("sb2", "events").toString().size(), 4200u * 1024);
  }
  File::removeDirectoryRecursive(dir);
}

TEST(Sb2ModStorageLimitTest, RefusalOverLimitChangesNothing) {
  auto dir = File::temporaryDirectory();
  String path = File::relativeTo(dir, "modstorage");
  String file = File::relativeTo(path, "mod.json");
  auto limits = ModStorage::Limits::fromConfig(Json(1), JsonObject{{"roomy", 2}});
  {
    ModStorage storage(path, limits);
    String chunk('x', 700 * 1024);
    storage.set("mod", "a", chunk);
    storage.flush();
    String onDisk = File::readFileString(file);
    size_t usage = storage.usage("mod");

    // Over the limit of 1 MiB: the set throws, the message names the mod and
    // the limit, and neither memory nor disk change.
    try {
      storage.set("mod", "b", chunk);
      FAIL() << "set over the limit did not throw";
    } catch (JsonException const& e) {
      String message = e.what();
      EXPECT_TRUE(message.contains("'mod'"));
      EXPECT_TRUE(message.contains(strf("{}", MiB)));
    }
    EXPECT_TRUE(storage.get("mod", "b").isNull());
    EXPECT_EQ(storage.usage("mod"), usage);
    // Replacing a value with one that does not fit keeps the old value.
    EXPECT_THROW(storage.set("mod", "a", String('z', MiB)), JsonException);
    EXPECT_EQ(storage.get("mod", "a"), Json(chunk));
    storage.flush();
    EXPECT_EQ(File::readFileString(file), onDisk);

    // The override of another mod is its own.
    storage.set("roomy", "a", chunk);
    storage.set("roomy", "b", chunk);
    EXPECT_THROW(storage.set("roomy", "c", chunk), JsonException);
  }
  File::removeDirectoryRecursive(dir);
}

TEST(Sb2ModStorageLimitTest, LoadedDataOverALowerLimit) {
  // Data written with a higher limit (our fork) and read with a lower one
  // (upstream's 4 MiB, or a lowered config) loads whole; sets that would not
  // bring it under the limit are refused, removals still work.
  auto dir = File::temporaryDirectory();
  String path = File::relativeTo(dir, "modstorage");
  {
    ModStorage storage(path, limitsOf(4 * MiB));
    storage.set("mod", "a", String('x', 3 * MiB));
    storage.set("mod", "b", String('x', 900 * 1024));
  }
  {
    ModStorage storage(path, limitsOf(2 * MiB));
    EXPECT_EQ(storage.keys("mod").size(), 2u);
    EXPECT_GT(storage.usage("mod"), storage.limit("mod"));
    EXPECT_THROW(storage.set("mod", "c", 1), JsonException);
    storage.set("mod", "a", Json());
    storage.set("mod", "c", 1);
    EXPECT_EQ(storage.get("mod", "c"), Json(1));
  }
  File::removeDirectoryRecursive(dir);
}

TEST(Sb2ModStorageLimitTest, UsageQuery) {
  auto dir = File::temporaryDirectory();
  String path = File::relativeTo(dir, "modstorage");
  Json value = JsonObject{{"price", 12.5}, {"tags", JsonArray{"ore", "fu"}}};
  size_t expected = entrySize("a", value) + entrySize("count", Json(7));
  {
    ModStorage storage(path);
    EXPECT_EQ(storage.usage("mod"), 0u);
    storage.set("mod", "a", value);
    storage.set("mod", "count", 7);
    EXPECT_EQ(storage.usage("mod"), expected);
    // Equal sets change nothing, replacing counts the old value out.
    storage.set("mod", "count", 7);
    EXPECT_EQ(storage.usage("mod"), expected);
    storage.set("mod", "count", 12345);
    EXPECT_EQ(storage.usage("mod"), expected - entrySize("count", Json(7)) + entrySize("count", Json(12345)));
    storage.set("mod", "count", 7);
    // Per mod.
    EXPECT_EQ(storage.usage("other"), 0u);
  }
  {
    // Counted again from the file after a restart.
    ModStorage storage(path);
    EXPECT_EQ(storage.usage("mod"), expected);
    storage.set("mod", "a", Json());
    EXPECT_EQ(storage.usage("mod"), entrySize("count", Json(7)));
    storage.clear("mod");
    EXPECT_EQ(storage.usage("mod"), 0u);
  }
  File::removeDirectoryRecursive(dir);
}

TEST(Sb2ModStorageLimitTest, AtomicWriteLeavesNoTemporaryFiles) {
  auto dir = File::temporaryDirectory();
  String path = File::relativeTo(dir, "modstorage");
  {
    ModStorage storage(path);
    storage.set("mod", "a", 1);
    storage.flush();
    storage.set("mod", "a", 2);
    storage.flush();
    auto files = File::dirList(path);
    ASSERT_EQ(files.size(), 1u);
    EXPECT_EQ(files[0].first, "mod.json");
  }
  File::removeDirectoryRecursive(dir);
}

TEST(Sb2ModStorageLimitTest, FailedWriteKeepsOldFileAndRetries) {
  auto dir = File::temporaryDirectory();
  String path = File::relativeTo(dir, "modstorage");
  String file = File::relativeTo(path, "mod.json");
  {
    ModStorage storage(path);
    storage.set("mod", "a", "old");
    storage.flush();

    // A directory where the temporary file goes makes the write fail.
    File::makeDirectory(file + ".new");
    storage.set("mod", "a", "new");
    s_storage = &storage;
    EXPECT_NONFATAL_FAILURE(s_storage->flush(), "Could not write mod storage of 'mod'");
    s_storage = nullptr;
    EXPECT_EQ(Json::parseJson(File::readFileString(file)).get("a"), Json("old"));

    // The change was not dropped: the next write stores it.
    File::removeDirectoryRecursive(file + ".new");
    storage.flush();
    EXPECT_EQ(Json::parseJson(File::readFileString(file)).get("a"), Json("new"));
  }
  File::removeDirectoryRecursive(dir);
}

TEST(Sb2ModStorageLimitTest, RecoversFromInterruptedReplace) {
  auto dir = File::temporaryDirectory();
  String path = File::relativeTo(dir, "modstorage");
  File::makeDirectory(path);
  // A crash after the new data was written, before it replaced the file.
  File::writeFile(String("{\"a\":\"new\"}"), File::relativeTo(path, "n.json.new"));
  // A crash while the old file was moved aside (File::rename on Windows).
  File::writeFile(String("{\"a\":\"old\"}"), File::relativeTo(path, "t.json.tmp"));
  {
    ModStorage storage(path);
    EXPECT_EQ(storage.get("n", "a"), Json("new"));
    EXPECT_EQ(storage.get("t", "a"), Json("old"));
  }
  EXPECT_TRUE(File::isFile(File::relativeTo(path, "n.json")));
  EXPECT_TRUE(File::isFile(File::relativeTo(path, "t.json")));
  File::removeDirectoryRecursive(dir);
}

TEST(Sb2ModStorageLimitTest, CorruptFileIsKeptNotOverwritten) {
  auto dir = File::temporaryDirectory();
  String path = File::relativeTo(dir, "modstorage");
  File::makeDirectory(path);
  String file = File::relativeTo(path, "mod.json");
  File::writeFile(String("{\"a\": [1, 2"), file);
  {
    ModStorage storage(path);
    s_storage = &storage;
    EXPECT_NONFATAL_FAILURE(s_storage->keys("mod"), "Could not read mod storage");
    s_storage = nullptr;
    EXPECT_TRUE(storage.keys("mod").empty());
    storage.set("mod", "b", 1);
    storage.flush();
  }
  // The new data is in mod.json, the unreadable file next to it.
  bool kept = false;
  for (auto const& f : File::dirList(path)) {
    if (f.first.beginsWith("mod.json.corrupt-")) {
      kept = true;
      EXPECT_EQ(File::readFileString(File::relativeTo(path, f.first)), "{\"a\": [1, 2");
    }
  }
  EXPECT_TRUE(kept);
  EXPECT_EQ(Json::parseJson(File::readFileString(file)).get("b"), Json(1));
  File::removeDirectoryRecursive(dir);
}

// Not a pass / fail check of speed (machines differ), it prints what a write
// of a large mod costs and only fails when it is absurdly slow.  The data is
// shaped like an event log: many small objects in a few keys.
TEST(Sb2ModStorageLimitTest, WriteTiming) {
  auto dir = File::temporaryDirectory();
  String path = File::relativeTo(dir, "modstorage");
  {
    ModStorage storage(path);
    for (size_t target : {4 * MiB, 16 * MiB, 31 * MiB}) {
      String mod = strf("timing{}", target / MiB);
      int64_t setMillis = 0;
      int64_t maxSetMillis = 0;
      size_t keyIndex = 0;
      while (storage.usage(mod) < target - 256 * 1024) {
        JsonArray events;
        for (int i = 0; i < 2000; ++i)
          events.append(JsonObject{{"t", (int64_t)(keyIndex * 2000 + i)}, {"kind", "convoy_arrived"},
              {"system", "alpha-7:12"}, {"price", 12.5 + i}, {"note", "+30% Apex blockade"}});
        int64_t start = Time::monotonicMilliseconds();
        storage.set(mod, strf("events.{}", keyIndex++), events);
        int64_t took = Time::monotonicMilliseconds() - start;
        setMillis += took;
        maxSetMillis = std::max(maxSetMillis, took);
      }
      int64_t start = Time::monotonicMilliseconds();
      storage.flush();
      int64_t flushMillis = Time::monotonicMilliseconds() - start;

      start = Time::monotonicMilliseconds();
      {
        ModStorage reader(path);
        EXPECT_EQ(reader.usage(mod), storage.usage(mod));
      }
      int64_t loadMillis = Time::monotonicMilliseconds() - start;

      // How much of the load is the json parser alone.
      start = Time::monotonicMilliseconds();
      Json::parseJson(File::readFileString(File::relativeTo(path, mod + ".json")));
      int64_t parseMillis = Time::monotonicMilliseconds() - start;

      std::cout << strf("[sb2-timing] {} MiB target: {} bytes in {} keys, sets {} ms total (max {} ms per ~{} KiB key), flush (serialize + write) {} ms, first load {} ms (of it parse {} ms)",
          target / MiB, storage.usage(mod), keyIndex, setMillis, maxSetMillis, storage.usage(mod) / keyIndex / 1024, flushMillis, loadMillis, parseMillis) << std::endl;
      EXPECT_LT(flushMillis, 30000);
    }
  }
  File::removeDirectoryRecursive(dir);
}
