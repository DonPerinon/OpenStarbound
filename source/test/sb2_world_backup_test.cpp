// sb2: F66 tests. World file backups: a backup of a loaded world equals the
// world after its sync, an unloaded world is copied as it is, commits wait
// while a copy runs and a copy that overlapped a commit is thrown away,
// restore is refused while the world is loaded and brings the old data back
// (the replaced file is kept as *.pre_restore), retention deletes the oldest
// backups, and every failure leaves no partial file behind.

#include "StarWorldBackup.hpp"
#include "StarWorldServer.hpp"
#include "StarWorldStorage.hpp"
#include "StarBTreeDatabase.hpp"
#include "StarMaterialDatabase.hpp"
#include "StarRoot.hpp"
#include "StarFile.hpp"
#include "StarTime.hpp"
#include "StarRandom.hpp"
#include "StarLogging.hpp"

#include "gtest/gtest.h"

using namespace Star;

namespace {

Vec2I const MarkPos(100, 100);
int64_t const WaitMs = 60000;

struct TempDir {
  String path;
  TempDir() : path(File::temporaryDirectory()) {}
  ~TempDir() {
    try {
      File::removeDirectoryRecursive(path);
    } catch (...) {}
  }
  String file(String const& name) const { return File::relativeTo(path, name); }
};

MaterialId material(String const& name) {
  return Root::singleton().materialDatabase()->materialId(name);
}

void setMark(WorldServer& world, String const& materialName) {
  auto materials = Root::singleton().materialDatabase();
  MaterialId mat = material(materialName);
  ServerTile* tile = world.modifyServerTile(MarkPos);
  ASSERT_TRUE(tile);
  tile->foreground = mat;
  tile->background = mat;
  tile->updateCollision(materials->materialCollisionKind(mat));
}

MaterialId markIn(String const& worldFile) {
  WorldServer world(File::open(worldFile, IOMode::ReadWrite));
  world.generateRegion(RectI(MarkPos, MarkPos + Vec2I(1, 1)));
  return world.material(MarkPos, TileLayer::Foreground);
}

// Creates a world file with the mark tile set to materialName and closes it.
void makeWorldFile(String const& path, String const& materialName) {
  WorldServer world(Vec2U(256, 256), File::open(path, IOMode::ReadWrite | IOMode::Truncate));
  world.generateRegion(RectI(64, 64, 160, 160));
  setMark(world, materialName);
  world.sync();
}

bool sameChunks(WorldChunks const& a, WorldChunks const& b) {
  size_t aCount = 0;
  for (auto const& p : a) {
    if (!p.second)
      continue;
    ++aCount;
    auto other = b.maybe(p.first);
    if (!other || !*other || **other != *p.second)
      return false;
  }
  size_t bCount = 0;
  for (auto const& p : b) {
    if (p.second)
      ++bCount;
  }
  return aCount == bCount;
}

StringList filesIn(String const& directory) {
  StringList files;
  if (!File::isDirectory(directory))
    return files;
  for (auto const& p : File::dirList(directory))
    files.append(p.first);
  return files;
}

bool anyPartial(String const& directory) {
  for (auto const& f : filesIn(directory)) {
    if (f.endsWith(".partial"))
      return true;
  }
  return false;
}

WorldBackup::Status waitDone(WorldBackup::Handle handle) {
  auto status = WorldBackup::wait(handle, WaitMs);
  EXPECT_TRUE(status.isValid());
  return status.value();
}

// Writes a valid world database of roughly `bytes` incompressible bytes.
void makeLargeWorldDatabase(String const& path, size_t bytes) {
  BTreeDatabase db;
  db.setContentIdentifier("World4");
  db.setKeySize(5);
  db.setIODevice(File::open(path, IOMode::ReadWrite | IOMode::Truncate));
  db.setBlockSize(2048);
  db.setAutoCommit(false);
  db.open();
  db.insert(ByteArray(5, 0), ByteArray(16, 1));
  RandomSource random(1234);
  size_t const valueSize = 64 * 1024;
  for (uint32_t i = 1; i * valueSize < bytes; ++i) {
    ByteArray key(5, 1);
    key[1] = (char)(i >> 24);
    key[2] = (char)(i >> 16);
    key[3] = (char)(i >> 8);
    key[4] = (char)i;
    ByteArray value(valueSize, 0);
    for (size_t j = 0; j < valueSize; j += 8) {
      uint64_t r = random.randu64();
      memcpy(value.ptr() + j, &r, 8);
    }
    db.insert(key, value);
  }
  db.commit();
  db.close(true);
}

}

TEST(Sb2WorldBackup, NamesAndTags) {
  EXPECT_EQ(WorldBackup::sanitizeTag("asl_12").value("<none>"), String("asl_12"));
  EXPECT_EQ(WorldBackup::sanitizeTag("Site 7!").value("<none>"), String("site_7_"));
  EXPECT_FALSE(WorldBackup::sanitizeTag("../.."));
  EXPECT_FALSE(WorldBackup::sanitizeTag(""));
  EXPECT_EQ(WorldBackup::sanitizeTag(String(std::string(80, 'a'))).value().size(), WorldBackup::MaxTagLength);

  EXPECT_EQ(WorldBackup::worldKey("/s/-12_34_-56_3_1.world").value("<none>"), String("-12_34_-56_3_1"));
  EXPECT_EQ(WorldBackup::worldKey("/s/unique-sb2_enc-ab12-3.world").value("<none>"), String("unique-sb2_enc-ab12-3"));
  EXPECT_FALSE(WorldBackup::worldKey("/s/abc.tempworld"));
  EXPECT_FALSE(WorldBackup::worldKey("/s/abc.system"));

  auto entry = WorldBackup::parseFileName("-12_34_-56_3_1.asl_7.1767225600000.world");
  ASSERT_TRUE(entry);
  EXPECT_EQ(entry->worldKey, String("-12_34_-56_3_1"));
  EXPECT_EQ(entry->tag, String("asl_7"));
  EXPECT_EQ(entry->timeMs, 1767225600000);
  EXPECT_FALSE(WorldBackup::parseFileName("a.b.c.world.partial"));
  EXPECT_FALSE(WorldBackup::parseFileName("a.b.12x.world"));
  EXPECT_FALSE(WorldBackup::parseFileName("a.b.world"));
  EXPECT_FALSE(WorldBackup::parseFileName("A.b.12.world"));
}

TEST(Sb2WorldBackup, LoadedWorldBackupEqualsWorldAfterSync) {
  TempDir dir;
  String worldFile = dir.file("sb2f66loaded.world");
  String backups = dir.file("backups");

  WorldServer world(Vec2U(256, 256), File::open(worldFile, IOMode::ReadWrite | IOMode::Truncate));
  world.generateRegion(RectI(64, 64, 160, 160));
  setMark(world, "dirt");

  // What WorldServer::sb2StartBackup does, with a private directory.
  world.sync();
  auto handle = WorldBackup::start(worldFile, "loaded", backups);
  auto status = waitDone(handle);
  ASSERT_EQ(status.state, WorldBackup::State::Done) << status.error;
  EXPECT_TRUE(status.path.beginsWith(backups));
  EXPECT_TRUE(File::isFile(status.path));
  EXPECT_FALSE(anyPartial(backups));

  EXPECT_TRUE(sameChunks(WorldStorage::getWorldChunksFromFile(status.path), world.readChunks()));
  EXPECT_EQ(markIn(status.path), material("dirt"));

  auto listed = WorldBackup::list(backups, String("sb2f66loaded"));
  ASSERT_EQ(listed.size(), 1u);
  EXPECT_EQ(listed[0].tag, String("loaded"));
  EXPECT_EQ(listed[0].bytes, (uint64_t)File::fileSize(status.path));
}

TEST(Sb2WorldBackup, WorldServerStartsBackupInTheStorageDirectory) {
  TempDir dir;
  String worldFile = dir.file("sb2f66direct.world");
  String backups = WorldBackup::defaultDirectory();
  {
    WorldServer world(Vec2U(256, 256), File::open(worldFile, IOMode::ReadWrite | IOMode::Truncate));
    world.generateRegion(RectI(64, 64, 160, 160));
    setMark(world, "dirt");
    auto status = waitDone(world.sb2StartBackup("direct"));
    ASSERT_EQ(status.state, WorldBackup::State::Done) << status.error;
    EXPECT_TRUE(File::isFile(status.path));
    EXPECT_EQ(markIn(status.path), material("dirt"));
    WorldBackup::remove(backups, status.path);
    EXPECT_FALSE(File::isFile(status.path));
  }

  // In-memory worlds have no file.
  WorldServer memoryWorld(Vec2U(256, 256), File::ephemeralFile());
  EXPECT_THROW(memoryWorld.sb2StartBackup("x"), WorldBackupException);
}

TEST(Sb2WorldBackup, UnloadedWorldBackup) {
  TempDir dir;
  String worldFile = dir.file("sb2f66cold.world");
  String backups = dir.file("backups");
  makeWorldFile(worldFile, "dirt");

  auto status = waitDone(WorldBackup::start(worldFile, "cold", backups));
  ASSERT_EQ(status.state, WorldBackup::State::Done) << status.error;
  EXPECT_TRUE(sameChunks(WorldStorage::getWorldChunksFromFile(status.path), WorldStorage::getWorldChunksFromFile(worldFile)));
  EXPECT_EQ(File::fileSize(status.path), File::fileSize(worldFile));
  EXPECT_EQ(markIn(status.path), material("dirt"));
}

TEST(Sb2WorldBackup, CommitsWaitWhileACopyHoldsTheWorld) {
  TempDir dir;
  String worldFile = dir.file("sb2f66hold.world");

  WorldServer world(Vec2U(256, 256), File::open(worldFile, IOMode::ReadWrite | IOMode::Truncate));
  world.generateRegion(RectI(64, 64, 160, 160));
  setMark(world, "dirt");
  world.sync();
  auto before = WorldStorage::getWorldChunksFromFile(worldFile);

  auto gate = WorldBackup::commitGate(worldFile);
  EXPECT_EQ(gate->openStorages.load(), 1);
  uint64_t sequence = gate->sequence.load();

  gate->holdStartMs = Time::monotonicMilliseconds();
  gate->holds.fetch_add(1);
  setMark(world, "cobblestone");
  world.sync();
  // The file did not change and no commit was marked.
  EXPECT_EQ(gate->sequence.load(), sequence);
  EXPECT_TRUE(sameChunks(WorldStorage::getWorldChunksFromFile(worldFile), before));

  gate->holds.fetch_sub(1);
  world.sync();
  EXPECT_EQ(gate->sequence.load(), sequence + 2);
  EXPECT_FALSE(sameChunks(WorldStorage::getWorldChunksFromFile(worldFile), before));
}

TEST(Sb2WorldBackup, CopyOverlappingACommitIsDiscarded) {
  TempDir dir;
  String worldFile = dir.file("sb2f66overlap.world");
  String backups = dir.file("backups");
  makeWorldFile(worldFile, "dirt");

  auto gate = WorldBackup::commitGate(worldFile);
  uint64_t stale = gate->sequence.load();
  gate->sequence.fetch_add(2); // a commit happened while the copy ran
  bool released = false;
  EXPECT_THROW(WorldBackup::copyBackup(worldFile, File::fileSize(worldFile), backups, "overlap", gate, stale,
                   WorldBackup::Settings(), [&]() { released = true; }),
      WorldBackupException);
  EXPECT_TRUE(released);
  EXPECT_TRUE(filesIn(backups).empty());

  // A commit that is writing right now refuses the start.
  gate->sequence.fetch_add(1);
  EXPECT_THROW(WorldBackup::start(worldFile, "busy", backups), WorldBackupException);
  gate->sequence.fetch_add(1);
  EXPECT_EQ(gate->holds.load(), 0);
}

TEST(Sb2WorldBackup, RestoreRefusedWhileLoaded) {
  TempDir dir;
  String worldFile = dir.file("sb2f66busy.world");
  String backups = dir.file("backups");
  makeWorldFile(worldFile, "dirt");
  auto status = waitDone(WorldBackup::start(worldFile, "busy", backups));
  ASSERT_EQ(status.state, WorldBackup::State::Done) << status.error;

  {
    WorldServer world(File::open(worldFile, IOMode::ReadWrite));
    try {
      WorldBackup::restore(worldFile, backups, status.path);
      ADD_FAILURE() << "restore of a loaded world was not refused";
    } catch (WorldBackupException const& e) {
      EXPECT_EQ(WorldBackup::errorText(e), String("loaded"));
    }
    EXPECT_EQ(filesIn(dir.path).size(), 2u); // world file and backups, nothing else
  }

  EXPECT_NO_THROW(WorldBackup::restore(worldFile, backups, status.path));
}

TEST(Sb2WorldBackup, RestoreRoundtripBringsOldDataBack) {
  TempDir dir;
  String worldFile = dir.file("sb2f66round.world");
  String backups = dir.file("backups");
  makeWorldFile(worldFile, "dirt");
  auto status = waitDone(WorldBackup::start(worldFile, "before", backups));
  ASSERT_EQ(status.state, WorldBackup::State::Done) << status.error;

  // The world changes after the backup.
  {
    WorldServer world(File::open(worldFile, IOMode::ReadWrite));
    world.generateRegion(RectI(64, 64, 160, 160));
    setMark(world, "cobblestone");
  }
  EXPECT_EQ(markIn(worldFile), material("cobblestone"));

  // Restore by file name only.
  String preRestore = WorldBackup::restore(worldFile, backups, File::baseName(status.path));
  EXPECT_EQ(markIn(worldFile), material("dirt"));
  ASSERT_FALSE(preRestore.empty());
  EXPECT_TRUE(preRestore.endsWith(".pre_restore"));
  EXPECT_EQ(markIn(preRestore), material("cobblestone"));
  // The backup stays, no temporary file is left.
  EXPECT_TRUE(File::isFile(status.path));
  EXPECT_FALSE(anyPartial(dir.path));

  // A missing world file (renamed to *.fail by the engine) is restored too.
  File::rename(worldFile, worldFile + ".1.fail");
  EXPECT_EQ(WorldBackup::restore(worldFile, backups, status.path), String());
  EXPECT_EQ(markIn(worldFile), material("dirt"));
}

TEST(Sb2WorldBackup, RestoreRefusesForeignAndOutsidePaths) {
  TempDir dir;
  String worldFile = dir.file("sb2f66one.world");
  String otherFile = dir.file("sb2f66two.world");
  String backups = dir.file("backups");
  makeWorldFile(worldFile, "dirt");
  makeWorldFile(otherFile, "dirt");
  auto other = waitDone(WorldBackup::start(otherFile, "x", backups));
  ASSERT_EQ(other.state, WorldBackup::State::Done) << other.error;

  // Another world's backup.
  EXPECT_THROW(WorldBackup::restore(worldFile, backups, other.path), WorldBackupException);
  // Paths outside the backup directory or not named like a backup.
  File::copy(other.path, dir.file(File::baseName(other.path)));
  EXPECT_THROW(WorldBackup::restore(otherFile, backups, dir.file(File::baseName(other.path))), WorldBackupException);
  EXPECT_THROW(WorldBackup::restore(otherFile, backups, "../sb2f66two.world"), WorldBackupException);
  EXPECT_THROW(WorldBackup::remove(backups, otherFile), WorldBackupException);
  EXPECT_THROW(WorldBackup::remove(backups, "sb2f66two.x.1.world"), WorldBackupException);
  // Nothing changed.
  EXPECT_EQ(markIn(worldFile), material("dirt"));
  EXPECT_TRUE(File::isFile(other.path));
}

TEST(Sb2WorldBackup, RetentionTrimsOldest) {
  TempDir dir;
  String worldFile = dir.file("sb2f66keep.world");
  String backups = dir.file("backups");
  makeWorldFile(worldFile, "dirt");
  File::makeDirectory(backups);
  uint64_t size = File::fileSize(worldFile);

  for (int64_t t : {1000, 2000, 3000, 4000})
    File::copy(worldFile, File::relativeTo(backups, strf("sb2f66keep.a.{}.world", t)));
  for (int64_t t : {500, 5000})
    File::copy(worldFile, File::relativeTo(backups, strf("sb2f66other.a.{}.world", t)));
  File::writeFile(String("not a backup"), File::relativeTo(backups, "notes.txt"));

  WorldBackup::Settings settings;
  settings.keepPerWorld = 2;
  String newest = File::relativeTo(backups, "sb2f66keep.a.4000.world");
  auto deleted = WorldBackup::trim(backups, "sb2f66keep", newest, settings);
  EXPECT_EQ(deleted.size(), 2u);
  auto kept = WorldBackup::list(backups, String("sb2f66keep"));
  ASSERT_EQ(kept.size(), 2u);
  EXPECT_EQ(kept[0].timeMs, 4000);
  EXPECT_EQ(kept[1].timeMs, 3000);
  EXPECT_EQ(WorldBackup::list(backups, String("sb2f66other")).size(), 2u);

  // Total size: 4 backups left, room for 2; the oldest overall go first.
  settings.keepPerWorld = 10;
  settings.maxTotalBytes = size * 2;
  WorldBackup::trim(backups, "sb2f66keep", newest, settings);
  auto all = WorldBackup::list(backups);
  ASSERT_EQ(all.size(), 2u);
  EXPECT_EQ(all[0].fileName, String("sb2f66other.a.5000.world"));
  EXPECT_EQ(all[1].fileName, String("sb2f66keep.a.4000.world"));

  // The backup just made is never deleted, even when it alone is too big.
  settings.maxTotalBytes = 1;
  WorldBackup::trim(backups, "sb2f66keep", newest, settings);
  all = WorldBackup::list(backups);
  ASSERT_EQ(all.size(), 1u);
  EXPECT_EQ(all[0].path, newest);
  EXPECT_TRUE(File::isFile(File::relativeTo(backups, "notes.txt")));
}

TEST(Sb2WorldBackup, FailuresLeaveNoPartialFiles) {
  TempDir dir;
  String backups = dir.file("backups");

  // Missing file, not a .world file, bad tag: refused at start.
  EXPECT_THROW(WorldBackup::start(dir.file("sb2f66missing.world"), "x", backups), WorldBackupException);
  File::writeFile(String("x"), dir.file("sb2f66.tempworld"));
  EXPECT_THROW(WorldBackup::start(dir.file("sb2f66.tempworld"), "x", backups), WorldBackupException);
  String worldFile = dir.file("sb2f66fail.world");
  makeWorldFile(worldFile, "dirt");
  EXPECT_THROW(WorldBackup::start(worldFile, "../..", backups), WorldBackupException);

  // A file that is not a world database: copied, validation fails, removed.
  String garbage = dir.file("sb2f66garbage.world");
  File::writeFile(String(std::string(100000, 'x')), garbage);
  auto status = waitDone(WorldBackup::start(garbage, "bad", backups));
  EXPECT_EQ(status.state, WorldBackup::State::Failed);
  EXPECT_FALSE(status.error.empty());
  EXPECT_TRUE(filesIn(backups).empty());

  // The backup directory cannot be created (a file is in the way).
  String blocked = dir.file("blocked");
  File::writeFile(String("x"), blocked);
  status = waitDone(WorldBackup::start(worldFile, "blocked", blocked));
  EXPECT_EQ(status.state, WorldBackup::State::Failed);
  EXPECT_FALSE(status.error.empty());

  // Every failure released its hold.
  EXPECT_EQ(WorldBackup::commitGate(worldFile)->holds.load(), 0);
  EXPECT_EQ(WorldBackup::commitGate(garbage)->holds.load(), 0);

  // Unknown handles.
  EXPECT_FALSE(WorldBackup::status(999999999));
  EXPECT_FALSE(WorldBackup::statusForLua(999999999).first);
}

TEST(Sb2WorldBackup, CopySpeed) {
  TempDir dir;
  String backups = dir.file("backups");
  for (size_t mb : {4, 48}) {
    String worldFile = dir.file(strf("sb2f66speed{}.world", mb));
    makeLargeWorldDatabase(worldFile, mb * 1024 * 1024);
    auto gate = WorldBackup::commitGate(worldFile);

    int64_t start = Time::monotonicMilliseconds();
    auto handle = WorldBackup::start(worldFile, "speed", backups);
    int64_t started = Time::monotonicMilliseconds();
    int64_t holdEnd = 0;
    while (true) {
      if (!holdEnd && gate->holds.load() == 0)
        holdEnd = Time::monotonicMilliseconds();
      auto s = WorldBackup::status(handle);
      if (!s || s->state != WorldBackup::State::Pending)
        break;
      Thread::sleep(1);
    }
    auto status = waitDone(handle);
    int64_t done = Time::monotonicMilliseconds();
    ASSERT_EQ(status.state, WorldBackup::State::Done) << status.error;
    double fileMb = File::fileSize(worldFile) / (1024.0 * 1024.0);
    Logger::info("Sb2WorldBackup speed: {:.1f} MB world: start() {} ms on the caller, world commits held {} ms, done after {} ms",
        fileMb, started - start, (holdEnd ? holdEnd : done) - start, done - start);
    std::cout << strf("[ sb2 F66 ] {:.1f} MB world: start() {} ms on the caller, commits held {} ms, backup done after {} ms\n",
        fileMb, started - start, (holdEnd ? holdEnd : done) - start, done - start);
    EXPECT_LT(started - start, 200);
  }
}
