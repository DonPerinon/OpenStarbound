// sb2: F68 tests. world.dungeonSites() lists the dungeons placed on a world:
// template dungeons and placeDungeon with an id are recorded at placement
// with exact names and bounds that contain every tile of the dungeon id,
// the record survives save + reload, worlds saved before F68 (no record)
// learn approximate legacy sites from the sectors they load, and a world
// without dungeons returns an empty list.

#include "StarWorldServer.hpp"
#include "StarWorldTemplate.hpp"
#include "StarWorldParameters.hpp"
#include "StarSkyParameters.hpp"
#include "StarWorldStorage.hpp"
#include "StarDungeonSites.hpp"
#include "StarWorldLuaBindings.hpp"
#include "StarLua.hpp"
#include "StarRoot.hpp"
#include "StarFile.hpp"
#include "StarJsonExtra.hpp"

#include "gtest/gtest.h"

using namespace Star;

namespace {

String const PrimaryDungeon = "avianvillage";
String const SecondDungeon = "humancamp";
Vec2U const WorldSize(1024, 512);
int const BaseHeight = 200;
Vec2I const SecondPos(700, 320);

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

WorldTemplatePtr dungeonWorldTemplate() {
  auto parameters = make_shared<FloatingDungeonWorldParameters>();
  parameters->typeName = "sb2f68test";
  parameters->threatLevel = 1.0f;
  parameters->worldSize = WorldSize;
  parameters->gravity = 80.0f;
  parameters->beamUpRule = BeamUpRule::Anywhere;
  parameters->dungeonBaseHeight = BaseHeight;
  parameters->dungeonSurfaceHeight = BaseHeight;
  parameters->dungeonUndergroundLevel = 0;
  parameters->primaryDungeon = PrimaryDungeon;
  parameters->ambientLightLevel = Color::Black;
  return make_shared<WorldTemplate>(parameters, SkyParameters(), 4242);
}

RectI boundsOf(Json const& site) {
  auto b = site.getArray("bounds");
  return RectI(b[0].toInt(), b[1].toInt(), b[2].toInt(), b[3].toInt());
}

Json siteById(Json const& sites, int dungeonId) {
  for (auto const& site : sites.iterateArray())
    if (site.getInt("dungeonId") == dungeonId)
      return site;
  return Json();
}

// Inclusive bounds on a wrapping x axis.
bool inBounds(RectI const& bounds, Vec2I const& pos, int width) {
  if (pos[1] < bounds.yMin() || pos[1] > bounds.yMax())
    return false;
  int x = pos[0];
  while (x < bounds.xMin())
    x += width;
  return x <= bounds.xMax();
}

// Loads the bounds padded by `pad`, then checks that every tile with the
// dungeon id is inside the bounds and that at least one is.
void expectTilesInside(WorldServer& world, RectI const& bounds, DungeonId dungeonId, int pad = 24) {
  int width = (int)WorldSize[0];
  RectI scan(bounds.xMin() - pad, std::max(0, bounds.yMin() - pad), bounds.xMax() + pad + 1, std::min((int)WorldSize[1], bounds.yMax() + pad + 1));
  world.generateRegion(scan);
  int inside = 0;
  int outside = 0;
  for (int x = scan.xMin(); x < scan.xMax(); ++x) {
    for (int y = scan.yMin(); y < scan.yMax(); ++y) {
      Vec2I pos(pmod(x, width), y);
      if (world.dungeonId(pos) != dungeonId)
        continue;
      if (inBounds(bounds, pos, width))
        ++inside;
      else
        ++outside;
    }
  }
  EXPECT_GT(inside, 0);
  EXPECT_EQ(outside, 0);
}

// Rewrites the world file's metadata without the F68 record, as if the world
// had been saved by a build before F68.
void stripDungeonSites(String const& worldFile) {
  WorldStorage storage(File::open(worldFile, IOMode::ReadWrite), WorldGeneratorFacadePtr());
  auto metadata = storage.worldMetadata();
  ASSERT_TRUE(metadata.content.contains("sb2DungeonSites"));
  metadata.content = metadata.content.eraseKey("sb2DungeonSites");
  storage.setWorldMetadata(metadata);
  storage.sync();
}

}

TEST(Sb2DungeonSites, EmptyWorldReturnsEmptyList) {
  WorldServer world(Vec2U(256, 256), File::ephemeralFile());
  world.generateRegion(RectI(64, 64, 192, 192));
  EXPECT_FALSE(world.dungeonSites().legacy());
  EXPECT_EQ(world.dungeonSitesJson(), Json(JsonArray()));
  EXPECT_TRUE(world.dungeonSiteAtJson({100, 100}).isNull());

  auto engine = LuaEngine::create();
  auto context = engine->createContext();
  context.setCallbacks("world", LuaBindings::makeWorldCallbacks(&world));
  context.load(R"SCRIPT(
      function count()
        local sites = world.dungeonSites()
        return type(sites), #sites, world.dungeonSite(0) == nil, world.dungeonSiteAt({100, 100}) == nil
      end
    )SCRIPT");
  auto result = context.invokePath<LuaTupleReturn<String, int, bool, bool>>("count");
  EXPECT_EQ(std::get<0>(result), "table");
  EXPECT_EQ(std::get<1>(result), 0);
  EXPECT_TRUE(std::get<2>(result));
  EXPECT_TRUE(std::get<3>(result));
}

TEST(Sb2DungeonSites, PlacedDungeonsAreRecordedWithExactBounds) {
  WorldServer world(dungeonWorldTemplate(), File::ephemeralFile());
  EXPECT_FALSE(world.dungeonSites().legacy());

  // second dungeon through the script path (world.placeDungeon with an id)
  ASSERT_TRUE(world.placeDungeon(SecondDungeon, SecondPos, DungeonId(1)));
  // without an id the tiles are not marked: not a site
  world.placeDungeon(SecondDungeon, Vec2I(100, 380));

  Json sites = world.dungeonSitesJson();
  ASSERT_EQ(sites.size(), 2u);

  Json primary = siteById(sites, 0);
  ASSERT_FALSE(primary.isNull());
  EXPECT_EQ(primary.getString("name"), PrimaryDungeon);
  EXPECT_EQ(primary.getString("source"), "recorded");
  EXPECT_EQ(primary.getString("origin"), "world");
  EXPECT_FALSE(primary.getBool("legacy"));
  EXPECT_FALSE(primary.getBool("nameGuess"));
  EXPECT_TRUE(primary.getBool("complete"));
  EXPECT_EQ(primary.getBool("protected"), world.getTileProtection(0));
  Vec2I anchor = jsonToVec2I(primary.get("anchor"));
  EXPECT_EQ(anchor[1], BaseHeight);
  EXPECT_GE(anchor[0], 0);
  EXPECT_LT(anchor[0], (int)WorldSize[0]);
  RectI primaryBounds = boundsOf(primary);
  EXPECT_GE(primaryBounds.xMin(), 0);
  EXPECT_LT(primaryBounds.xMin(), (int)WorldSize[0]);
  EXPECT_GT(primaryBounds.width(), 8);
  expectTilesInside(world, primaryBounds, 0);

  Json second = siteById(sites, 1);
  ASSERT_FALSE(second.isNull());
  EXPECT_EQ(second.getString("name"), SecondDungeon);
  EXPECT_EQ(second.getString("origin"), "script");
  EXPECT_EQ(jsonToVec2I(second.get("anchor")), SecondPos);
  RectI secondBounds = boundsOf(second);
  expectTilesInside(world, secondBounds, 1);

  // lookup by id and by tile
  EXPECT_EQ(world.dungeonSiteJson(1), second);
  Maybe<Vec2I> tileOfSecond;
  for (int x = secondBounds.xMin(); x <= secondBounds.xMax() && !tileOfSecond; ++x)
    for (int y = secondBounds.yMin(); y <= secondBounds.yMax() && !tileOfSecond; ++y)
      if (world.dungeonId({x, y}) == 1)
        tileOfSecond = Vec2I(x, y);
  ASSERT_TRUE(tileOfSecond.isValid());
  EXPECT_EQ(world.dungeonSiteAtJson(*tileOfSecond), second);
  EXPECT_TRUE(world.dungeonSiteAtJson({secondBounds.xMax() + 40, 20}).isNull());

  // Lua shape
  auto engine = LuaEngine::create();
  auto context = engine->createContext();
  context.setCallbacks("world", LuaBindings::makeWorldCallbacks(&world));
  context.load(R"SCRIPT(
      function first()
        local sites = world.dungeonSites()
        local s = sites[1]
        return #sites, s.name, s.dungeonId, s.bounds[1], s.bounds[4], s.anchor[2], s.source, s.protected
      end
    )SCRIPT");
  auto lua = context.invokePath<LuaTupleReturn<int, String, int, int, int, int, String, bool>>("first");
  EXPECT_EQ(std::get<0>(lua), 2);
  EXPECT_EQ(std::get<1>(lua), PrimaryDungeon);
  EXPECT_EQ(std::get<2>(lua), 0);
  EXPECT_EQ(std::get<3>(lua), primaryBounds.xMin());
  EXPECT_EQ(std::get<4>(lua), primaryBounds.yMax());
  EXPECT_EQ(std::get<5>(lua), BaseHeight);
  EXPECT_EQ(std::get<6>(lua), "recorded");
  EXPECT_EQ(std::get<7>(lua), world.getTileProtection(0));
}

TEST(Sb2DungeonSites, RecordSurvivesSaveAndReload) {
  TempDir dir;
  String worldFile = dir.file("sites.world");
  Json before;
  {
    WorldServer world(dungeonWorldTemplate(), File::open(worldFile, IOMode::ReadWrite | IOMode::Truncate));
    ASSERT_TRUE(world.placeDungeon(SecondDungeon, SecondPos, DungeonId(1)));
    before = world.dungeonSitesJson();
    ASSERT_EQ(before.size(), 2u);
    world.sync();
  }
  {
    WorldServer world(File::open(worldFile, IOMode::ReadWrite));
    EXPECT_FALSE(world.dungeonSites().legacy());
    EXPECT_EQ(world.dungeonSitesJson(), before);
  }
}

TEST(Sb2DungeonSites, LegacyWorldLearnsSitesFromLoadedSectors) {
  TempDir dir;
  String worldFile = dir.file("legacy.world");
  RectI recorded;
  {
    WorldServer world(dungeonWorldTemplate(), File::open(worldFile, IOMode::ReadWrite | IOMode::Truncate));
    recorded = boundsOf(siteById(world.dungeonSitesJson(), 0));
    world.sync();
  }
  stripDungeonSites(worldFile);

  {
    WorldServer world(File::open(worldFile, IOMode::ReadWrite));
    EXPECT_TRUE(world.dungeonSites().legacy());
    // load the whole dungeon area
    world.generateRegion(RectI(recorded.xMin() - 32, std::max(0, recorded.yMin() - 32), recorded.xMax() + 33, recorded.yMax() + 33));
    Json legacy = siteById(world.dungeonSitesJson(), 0);
    ASSERT_FALSE(legacy.isNull());
    EXPECT_EQ(legacy.getString("source"), "legacy");
    EXPECT_TRUE(legacy.getBool("legacy"));
    EXPECT_FALSE(legacy.getBool("complete"));
    EXPECT_TRUE(legacy.getBool("nameGuess"));
    EXPECT_EQ(legacy.getString("name"), PrimaryDungeon);
    EXPECT_FALSE(legacy.contains("anchor"));
    // the scan sees exactly the marked tiles: inside the placement bounds
    RectI scanned = boundsOf(legacy);
    EXPECT_TRUE(inBounds(recorded, scanned.min(), (int)WorldSize[0]));
    EXPECT_TRUE(inBounds(recorded, scanned.max(), (int)WorldSize[0]));
    expectTilesInside(world, scanned, 0);

    // a dungeon placed now is recorded exactly even on a legacy world
    ASSERT_TRUE(world.placeDungeon(SecondDungeon, SecondPos, DungeonId(1)));
    EXPECT_EQ(siteById(world.dungeonSitesJson(), 1).getString("source"), "recorded");
    world.sync();
  }
  {
    // the legacy flag and the learnt sites persist
    WorldServer world(File::open(worldFile, IOMode::ReadWrite));
    EXPECT_TRUE(world.dungeonSites().legacy());
    EXPECT_EQ(siteById(world.dungeonSitesJson(), 0).getString("source"), "legacy");
    EXPECT_EQ(siteById(world.dungeonSitesJson(), 1).getString("source"), "recorded");
  }
}

TEST(Sb2DungeonSites, StoreValidationAndWrapping) {
  // unknown version and bad entries refuse to load
  EXPECT_THROW(DungeonSites::fromJson(JsonObject{{"v", 2}}, true), DungeonSitesException);
  EXPECT_THROW(DungeonSites::fromJson(JsonObject{{"v", 1}, {"sites", JsonArray{JsonObject{{"dungeonId", 65535}, {"bounds", JsonArray{0, 0, 1, 1}}}}}}, true), DungeonSitesException);
  EXPECT_THROW(DungeonSites::fromJson(JsonObject{{"v", 1}, {"sites", JsonArray{JsonObject{{"dungeonId", 3}, {"bounds", JsonArray{5, 0, 1, 1}}}}}}, true), DungeonSitesException);
  EXPECT_TRUE(DungeonSites::fromJson(Json(), true).legacy());
  EXPECT_FALSE(DungeonSites::fromJson(Json(), false).legacy());

  // meta ids are never sites
  DungeonSites sites;
  EXPECT_FALSE(sites.record(BiomeMicroDungeonId, "x", {0, 0}, {RectI(0, 0, 4, 4)}, "script", 100));
  EXPECT_FALSE(sites.record(NoDungeonId, "x", {0, 0}, {RectI(0, 0, 4, 4)}, "script", 100));
  EXPECT_TRUE(sites.empty());

  // raw bounds across the seam: x0 wraps into [0, width), span kept
  ASSERT_TRUE(sites.record(0, "seam", {-5, 10}, {RectI(-10, 0, 5, 20)}, "world", 100));
  auto seam = sites.site(0);
  ASSERT_TRUE(seam.isValid());
  EXPECT_EQ(seam->bounds, RectI(90, 0, 105, 20));
  EXPECT_EQ(seam->anchor, Maybe<Vec2I>(Vec2I(95, 10)));
  EXPECT_EQ(DungeonSites::fromJson(sites.toJson(), true).site(0)->bounds, seam->bounds);

  // circular union picks the short way round
  EXPECT_EQ(DungeonSites::extendWrapped(RectI(95, 0, 99, 0), RectI(0, 0, 3, 0), 100), RectI(95, 0, 103, 0));
  EXPECT_EQ(DungeonSites::extendWrapped(RectI(10, 0, 20, 0), RectI(30, 5, 40, 5), 100), RectI(10, 0, 40, 5));
  EXPECT_EQ(DungeonSites::extendWrapped(RectI(0, 0, 60, 0), RectI(70, 0, 99, 0), 100), RectI(70, 0, 160, 0));

  // legacy observation only on legacy records, never over recorded sites
  EXPECT_FALSE(sites.legacy());
  sites.observe(1, RectI(0, 0, 3, 3), String("guess"), 100);
  EXPECT_FALSE(sites.site(1).isValid());
  auto legacy = DungeonSites::fromJson(Json(), true);
  legacy.observe(2, RectI(50, 0, 60, 10), String("guess"), 100);
  legacy.observe(2, RectI(61, 0, 70, 12), String("other"), 100);
  ASSERT_TRUE(legacy.site(2).isValid());
  EXPECT_EQ(legacy.site(2)->bounds, RectI(50, 0, 70, 12));
  EXPECT_EQ(legacy.site(2)->name, Maybe<String>(String("guess")));
  EXPECT_TRUE(legacy.site(2)->nameGuess);
}
