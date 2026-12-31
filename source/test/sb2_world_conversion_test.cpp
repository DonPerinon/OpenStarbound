// sb2: F48 lazy world conversion tests (config, spec validation, tile rule,
// player tiles untouched, budget, unloaded sector converted on load and only
// once, save and reload mid job, cancel, idempotent re-apply, F21 filter,
// measured cost).

#include "StarWorldConversion.hpp"
#include "StarWorldServer.hpp"
#include "StarWorldTemplate.hpp"
#include "StarSkyParameters.hpp"
#include "StarMaterialDatabase.hpp"
#include "StarLiquidsDatabase.hpp"
#include "StarBiome.hpp"
#include "StarJsonExtra.hpp"
#include "StarRoot.hpp"
#include "StarAssets.hpp"
#include "StarFile.hpp"
#include "StarTime.hpp"

#include "gtest/gtest.h"

using namespace Star;

namespace {

WorldConversionConfig enabledConfig(unsigned tilesPerTick = 1 << 20) {
  WorldConversionConfig config;
  config.enabled = true;
  config.tilesPerTick = tilesPerTick;
  // tests count tiles, not time
  config.msPerTick = 100.0;
  return config;
}

MaterialId material(String const& name) {
  return Root::singleton().materialDatabase()->materialId(name);
}

LiquidId liquid(String const& name) {
  return Root::singleton().liquidsDatabase()->liquidId(name);
}

// Natural (world generated) tiles: no dungeon id.
void fillNatural(WorldServer& world, RectI const& rect, MaterialId foreground, MaterialId background) {
  auto materials = Root::singleton().materialDatabase();
  for (int x = rect.xMin(); x < rect.xMax(); ++x) {
    for (int y = rect.yMin(); y < rect.yMax(); ++y) {
      ServerTile* tile = world.modifyServerTile({x, y});
      ASSERT_TRUE(tile) << x << "," << y;
      tile->foreground = foreground;
      tile->background = background;
      tile->dungeonId = NoDungeonId;
      tile->updateCollision(materials->materialCollisionKind(foreground));
    }
  }
}

Json iceToWater(String const& id, Json area = "world") {
  return JsonObject{
    {"id", id},
    {"area", area},
    {"materials", JsonObject{{"ice", JsonObject{{"liquid", "water"}, {"background", "dirt"}}}}},
    {"liquids", JsonObject{{"poison", "water"}}}
  };
}

void drain(WorldServer& world, int maxTicks = 1000) {
  for (int i = 0; i < maxTicks && world.conversionStatus({}).getUInt("queuedSectors") > 0; ++i)
    world.updateConversions();
}

size_t countForeground(WorldServer& world, RectI const& rect, MaterialId id) {
  size_t count = 0;
  for (int x = rect.xMin(); x < rect.xMax(); ++x) {
    for (int y = rect.yMin(); y < rect.yMax(); ++y) {
      if (world.getServerTile({x, y}).foreground == id)
        ++count;
    }
  }
  return count;
}

}

TEST(Sb2WorldConversionTest, ConfigDefaultsAndValidation) {
  auto config = WorldConversionConfig::fromJson(Json());
  EXPECT_FALSE(config.enabled);
  EXPECT_EQ(config.tilesPerTick, 4096u);
  EXPECT_DOUBLE_EQ(config.msPerTick, 1.0);
  EXPECT_EQ(config.maxJobs, 8u);
  EXPECT_TRUE(config.reapplyBiomeFilter);

  EXPECT_THROW(WorldConversionConfig::fromJson(JsonObject{{"schema_version", 2}}), WorldConversionException);
  EXPECT_THROW(WorldConversionConfig::fromJson(JsonObject{{"tiles_per_tick", 0}}), WorldConversionException);
  EXPECT_THROW(WorldConversionConfig::fromJson(JsonObject{{"ms_per_tick", 0}}), WorldConversionException);
  EXPECT_THROW(WorldConversionConfig::fromJson(JsonObject{{"max_jobs", 0}}), WorldConversionException);
  EXPECT_TRUE(WorldConversionConfig::fromJson(JsonObject{{"enabled", true}}).enabled);
}

TEST(Sb2WorldConversionTest, ForkAssetsKeepConversionOff) {
  auto assets = Root::singleton().assets();
  auto config = WorldConversionConfig::fromJson(assets->json("/configs/sb2_world_conversion.config"));
  EXPECT_FALSE(config.enabled);

  WorldServer world(Vec2U(256, 256), File::ephemeralFile());
  EXPECT_FALSE(world.conversionConfig().enabled);
  auto error = world.queueConversion(iceToWater("t"));
  ASSERT_TRUE(error.isValid());
  EXPECT_TRUE(error->contains("disabled"));
  EXPECT_TRUE(world.conversionState().jobs.empty());
  EXPECT_FALSE(world.conversionStatus({}).getBool("enabled"));
  ServerTile tile;
  tile.dungeonId = ConstructionDungeonId;
  EXPECT_FALSE(world.conversionKeepsTile(tile));
}

TEST(Sb2WorldConversionTest, SpecValidation) {
  Vec2U size(256, 256);
  auto create = [&](Json spec) { return WorldConversionJob::create(spec, 1, size, 100, 16); };

  auto job = create(iceToWater("ok"));
  EXPECT_EQ(job.id, "ok");
  EXPECT_EQ(job.sectorsTotal, 64u);
  EXPECT_TRUE(job.rules.skipModified);
  EXPECT_FALSE(job.rules.skipDungeons);
  EXPECT_EQ(jsonToStringList(job.spec.get("skip")), StringList({"construction", "protected", "modified"}));
  ASSERT_TRUE(job.rules.materials.contains(material("ice")));
  EXPECT_EQ(job.rules.materials.get(material("ice")).liquid, liquid("water"));

  // surface: rows from the underground level up
  auto surface = create(iceToWater("s", "surface"));
  ASSERT_EQ(surface.rects.size(), 1u);
  EXPECT_EQ(surface.rects[0], RectI(0, 100, 256, 256));
  EXPECT_EQ(surface.sectorsTotal, 8u * 5u);

  // rect across the x wrap, clamped in y
  auto wrapped = create(iceToWater("w", JsonArray{240, -10, 270, 40}));
  EXPECT_EQ(wrapped.rects.size(), 2u);
  EXPECT_EQ(wrapped.sectorsTotal, 4u);
  EXPECT_TRUE(wrapped.contains(Vec2S(0, 0)));
  EXPECT_TRUE(wrapped.contains(Vec2S(7, 1)));
  EXPECT_FALSE(wrapped.contains(Vec2S(3, 0)));

  // skip without "modified", "construction" and "protected" are always on
  auto skip = create(JsonObject{{"id", "k"}, {"liquids", JsonObject{{"poison", "none"}}}, {"skip", JsonArray{"dungeons"}}});
  EXPECT_FALSE(skip.rules.skipModified);
  EXPECT_TRUE(skip.rules.skipDungeons);
  EXPECT_EQ(skip.rules.liquids.get(liquid("poison")), EmptyLiquidId);

  auto refused = [&](Json spec, String const& part) {
    try {
      create(spec);
      ADD_FAILURE() << "accepted " << spec.repr();
    } catch (WorldConversionException const& e) {
      EXPECT_TRUE(WorldConversion::reason(e).contains(part)) << WorldConversion::reason(e);
    }
  };
  refused(JsonObject{{"liquids", JsonObject{{"poison", "water"}}}}, "id");
  refused(JsonObject{{"id", "x"}}, "nothing to convert");
  refused(JsonObject{{"id", "x"}, {"liquids", JsonObject{{"sb2_nope", "water"}}}}, "sb2_nope");
  refused(JsonObject{{"id", "x"}, {"materials", JsonObject{{"ice", "sb2_nope"}}}}, "sb2_nope");
  refused(JsonObject{{"id", "x"}, {"materials", JsonObject{{"ice", JsonObject{{"liquid", "water"}, {"x", 1}}}}}}, "unknown field");
  refused(JsonObject{{"id", "x"}, {"liquids", JsonObject{{"poison", "water"}, {"water", "none"}}}}, "chains");
  refused(JsonObject{{"id", "x"}, {"materials", JsonObject{{"ice", JsonObject{{"liquid", "water"}}}}}, {"liquids", JsonObject{{"water", "poison"}}}}, "chains");
  refused(JsonObject{{"id", "x"}, {"area", "moon"}, {"liquids", JsonObject{{"poison", "water"}}}}, "area");
  refused(JsonObject{{"id", "x"}, {"area", JsonArray{10, 10, 5, 20}}, {"liquids", JsonObject{{"poison", "water"}}}}, "x1 < x2");
  refused(JsonObject{{"id", "x"}, {"area", JsonArray{0, 300, 10, 400}}, {"liquids", JsonObject{{"poison", "water"}}}}, "outside");
  refused(JsonObject{{"id", "x"}, {"skip", JsonArray{"players"}}, {"liquids", JsonObject{{"poison", "water"}}}}, "unknown skip");
  refused(JsonObject{{"id", "x"}, {"protect", JsonArray{JsonObject{{"center", JsonArray{1, 2}}}}}, {"liquids", JsonObject{{"poison", "water"}}}}, "protect");
  refused(JsonObject{{"id", "x"}, {"colour", 1}, {"liquids", JsonObject{{"poison", "water"}}}}, "unknown conversion field");
}

TEST(Sb2WorldConversionTest, TileRule) {
  auto materials = Root::singleton().materialDatabase();
  auto ice = material("ice");
  auto dirt = material("dirt");
  auto hue = [](BiomeIndex, MaterialId) { return MaterialHue(); };
  auto noProtected = [](DungeonId) { return false; };

  auto job = WorldConversionJob::create(JsonObject{
      {"id", "r"},
      {"materials", JsonObject{{"ice", JsonObject{{"liquid", "water"}}}, {"snow", "dirt"}}},
      {"liquids", JsonObject{{"poison", "none"}}}
    }, 1, Vec2U(256, 256), 0, 16);

  ServerTile tile;
  tile.foreground = ice;
  tile.background = ice;
  tile.updateCollision(materials->materialCollisionKind(ice));
  auto result = WorldConversion::convertTile(tile, job.rules, *materials, hue);
  EXPECT_TRUE(result.foreground);
  EXPECT_TRUE(result.liquid);
  EXPECT_FALSE(result.background);
  EXPECT_EQ(tile.foreground, EmptyMaterialId);
  EXPECT_EQ(tile.background, ice);
  EXPECT_EQ(tile.getCollision(), CollisionKind::None);
  EXPECT_EQ(tile.liquid.liquid, liquid("water"));
  EXPECT_FLOAT_EQ(tile.liquid.level, 1.0f);
  // idempotent: a second pass changes nothing
  EXPECT_FALSE(WorldConversion::convertTile(tile, job.rules, *materials, hue).changed());

  ServerTile snowTile;
  snowTile.foreground = material("snow");
  snowTile.background = material("snow");
  snowTile.updateCollision(CollisionKind::Block);
  result = WorldConversion::convertTile(snowTile, job.rules, *materials, hue);
  EXPECT_TRUE(result.foreground && result.background);
  EXPECT_EQ(snowTile.foreground, dirt);
  EXPECT_EQ(snowTile.background, dirt);
  EXPECT_EQ(snowTile.getCollision(), materials->materialCollisionKind(dirt));

  ServerTile poisonTile;
  poisonTile.liquid = LiquidStore::endless(liquid("poison"), 3.0f);
  result = WorldConversion::convertTile(poisonTile, job.rules, *materials, hue);
  EXPECT_TRUE(result.liquid);
  EXPECT_EQ(poisonTile.liquid.liquid, EmptyLiquidId);

  // endless ocean sources keep being sources of the new liquid
  auto toWater = WorldConversionJob::create(JsonObject{{"id", "o"}, {"liquids", JsonObject{{"poison", "water"}}}}, 1, Vec2U(256, 256), 0, 16);
  ServerTile ocean;
  ocean.liquid = LiquidStore::endless(liquid("poison"), 3.0f);
  WorldConversion::convertTile(ocean, toWater.rules, *materials, hue);
  EXPECT_EQ(ocean.liquid.liquid, liquid("water"));
  EXPECT_TRUE(ocean.liquid.source);

  // skip rules
  ServerTile skipped;
  skipped.dungeonId = ConstructionDungeonId;
  EXPECT_TRUE(WorldConversion::skipTile(skipped, job.rules, noProtected));
  skipped.dungeonId = DestroyedBlockDungeonId;
  EXPECT_TRUE(WorldConversion::skipTile(skipped, job.rules, noProtected));
  auto noModified = job.rules;
  noModified.skipModified = false;
  EXPECT_FALSE(WorldConversion::skipTile(skipped, noModified, noProtected));
  skipped.dungeonId = 5;
  EXPECT_FALSE(WorldConversion::skipTile(skipped, job.rules, noProtected));
  EXPECT_TRUE(WorldConversion::skipTile(skipped, job.rules, [](DungeonId id) { return id == 5; }));
  auto noDungeons = job.rules;
  noDungeons.skipDungeons = true;
  EXPECT_TRUE(WorldConversion::skipTile(skipped, noDungeons, noProtected));
  skipped.dungeonId = NoDungeonId;
  EXPECT_FALSE(WorldConversion::skipTile(skipped, job.rules, noProtected));
  skipped.rootSource = Vec2I(1, 1);
  EXPECT_TRUE(WorldConversion::skipTile(skipped, job.rules, noProtected));
}

TEST(Sb2WorldConversionTest, PlayerTilesUntouched) {
  auto ice = material("ice");
  WorldServer world(Vec2U(256, 256), File::ephemeralFile());
  world.setConversionConfig(enabledConfig());
  RectI lake(32, 32, 96, 64);
  world.generateRegion(lake.padded(32));
  fillNatural(world, lake, ice, ice);

  // player wall placed through the normal modification path
  Vec2I wallTop(60, 64);
  auto unapplied = world.applyTileModifications({{wallTop, PlaceMaterial{TileLayer::Foreground, ice, {}, TileCollisionOverride::None}}}, true);
  EXPECT_TRUE(unapplied.empty());
  EXPECT_EQ(world.getServerTile(wallTop).dungeonId, ConstructionDungeonId);
  // player built tiles in the lake, a protected dungeon and a mined tile
  world.modifyServerTile({40, 40})->dungeonId = ConstructionDungeonId;
  world.setTileProtection(DungeonId(7), true);
  world.modifyServerTile({41, 40})->dungeonId = 7;
  world.modifyServerTile({42, 40})->dungeonId = DestroyedBlockDungeonId;
  // poison inside a player tank (background is player built)
  ServerTile* tank = world.modifyServerTile({43, 70});
  tank->background = ice;
  tank->dungeonId = ConstructionDungeonId;
  tank->liquid = LiquidStore::filled(liquid("poison"), 1.0f);

  Json spec = iceToWater("lake", JsonArray{0, 0, 128, 96});
  spec = spec.set("protect", JsonArray{JsonObject{{"center", JsonArray{90, 50}}, {"radius", 3}}});
  EXPECT_FALSE(world.queueConversion(spec).isValid());
  drain(world);

  EXPECT_EQ(world.getServerTile(wallTop).foreground, ice);
  EXPECT_EQ(world.getServerTile({40, 40}).foreground, ice);
  EXPECT_EQ(world.getServerTile({41, 40}).foreground, ice);
  EXPECT_EQ(world.getServerTile({42, 40}).foreground, ice);
  EXPECT_EQ(world.getServerTile({43, 70}).liquid.liquid, liquid("poison"));
  EXPECT_EQ(world.getServerTile({90, 50}).foreground, ice);
  EXPECT_EQ(world.getServerTile({92, 50}).foreground, ice);
  EXPECT_EQ(world.getServerTile({93, 50}).foreground, EmptyMaterialId);

  // natural tiles converted
  auto const& natural = world.getServerTile({50, 50});
  EXPECT_EQ(natural.foreground, EmptyMaterialId);
  EXPECT_EQ(natural.background, material("dirt"));
  EXPECT_EQ(natural.liquid.liquid, liquid("water"));
  // 64 x 32 lake: 3 skipped tiles and the protect circle (r 3, tile
  // centres: 32 tiles) are still ice
  size_t left = countForeground(world, lake, ice);
  EXPECT_EQ(left, 3u + 32u);

  auto status = world.conversionStatus(String("lake"));
  EXPECT_EQ(status.getString("status"), "complete");
  EXPECT_EQ(status.getUInt("tilesChanged"), 64u * 32u - left);
}

TEST(Sb2WorldConversionTest, BudgetRespected) {
  WorldServer world(Vec2U(256, 256), File::ephemeralFile());
  world.generateRegion(RectI(0, 0, 256, 256));
  fillNatural(world, RectI(0, 0, 256, 256), material("ice"), material("ice"));
  world.setConversionConfig(enabledConfig(2048));
  EXPECT_FALSE(world.queueConversion(iceToWater("budget")).isValid());

  int ticks = 0;
  while (world.conversionStatus({}).getUInt("queuedSectors") > 0) {
    world.updateConversions();
    auto const& tick = world.lastConversionTick();
    EXPECT_LE(tick.tiles, 2048u + 1024u);
    EXPECT_GE(tick.sectors, 1u);
    ++ticks;
    ASSERT_LT(ticks, 100);
  }
  EXPECT_EQ(ticks, 32);
  EXPECT_EQ(world.conversionStatus(String("budget")).getString("status"), "complete");

  // time budget: a tiny ms budget still converts one sector per tick
  WorldServer slow(Vec2U(256, 256), File::ephemeralFile());
  slow.generateRegion(RectI(0, 0, 256, 256));
  fillNatural(slow, RectI(0, 0, 256, 256), material("ice"), material("ice"));
  auto config = enabledConfig();
  config.msPerTick = 0.000001;
  slow.setConversionConfig(config);
  EXPECT_FALSE(slow.queueConversion(iceToWater("slow")).isValid());
  slow.updateConversions();
  EXPECT_EQ(slow.lastConversionTick().sectors, 1u);
  EXPECT_EQ(slow.conversionStatus(String("slow")).getUInt("sectorsDone"), 1u);

  // the world update drives it as well
  for (int i = 0; i < 70; ++i)
    slow.update(1.0f / 60.0f);
  EXPECT_EQ(slow.conversionStatus(String("slow")).getString("status"), "complete");
}

TEST(Sb2WorldConversionTest, UnloadedSectorConvertedOnLoadOnlyOnce) {
  auto ice = material("ice");
  String path = File::temporaryFileName();
  RectI near(0, 0, 64, 64);     // sectors (0..1, 0..1)
  RectI far(160, 160, 224, 224); // sectors (5..6, 5..6)
  {
    WorldServer world(make_shared<WorldTemplate>(Vec2U(256, 256)), File::open(path, IOMode::ReadWrite | IOMode::Truncate));
    world.generateRegion(RectI(0, 0, 256, 256));
    fillNatural(world, near, ice, ice);
    fillNatural(world, far, ice, ice);
  }
  {
    WorldServer world(File::open(path, IOMode::ReadWrite));
    // nothing loaded: the world init may have activated its start region
    world.unloadAll(true);
    world.setConversionConfig(enabledConfig());
    world.generateRegion(near);
    EXPECT_FALSE(world.queueConversion(iceToWater("load")).isValid());
    drain(world);
    EXPECT_EQ(countForeground(world, near, ice), 0u);
    auto status = world.conversionStatus(String("load"));
    EXPECT_EQ(status.getString("status"), "active");
    size_t doneBefore = status.getUInt("sectorsDone");
    EXPECT_EQ(doneBefore, 4u);

    // the far sectors load: converted on the next tick, without a budget scan
    world.generateRegion(far);
    EXPECT_GT(world.conversionStatus({}).getUInt("queuedSectors"), 0u);
    drain(world);
    EXPECT_EQ(countForeground(world, far, ice), 0u);
    EXPECT_GT(world.conversionStatus(String("load")).getUInt("sectorsDone"), doneBefore);

    // a sector is never converted twice: natural ice put back stays after
    // an unload and a reload
    fillNatural(world, RectI(0, 0, 32, 32), ice, ice);
    world.unloadAll(true);
    world.generateRegion(RectI(0, 0, 32, 32));
    drain(world);
    EXPECT_EQ(countForeground(world, RectI(0, 0, 32, 32), ice), 32u * 32u);
  }
  File::remove(path);
}

TEST(Sb2WorldConversionTest, SaveAndReloadMidJob) {
  auto ice = material("ice");
  String path = File::temporaryFileName();
  size_t doneAtSave;
  {
    WorldServer world(make_shared<WorldTemplate>(Vec2U(256, 256)), File::open(path, IOMode::ReadWrite | IOMode::Truncate));
    world.generateRegion(RectI(0, 0, 256, 256));
    fillNatural(world, RectI(0, 0, 256, 256), ice, ice);
    world.setConversionConfig(enabledConfig(1024));
    EXPECT_FALSE(world.queueConversion(iceToWater("save")).isValid());
    for (int i = 0; i < 10; ++i)
      world.updateConversions();
    doneAtSave = world.conversionStatus(String("save")).getUInt("sectorsDone");
    EXPECT_EQ(doneAtSave, 10u);
  }
  {
    // the fork ships disabled: the job is kept, not processed
    WorldServer world(File::open(path, IOMode::ReadWrite));
    EXPECT_FALSE(world.conversionConfig().enabled);
    auto status = world.conversionStatus(String("save"));
    ASSERT_TRUE(status.isType(Json::Type::Object));
    EXPECT_EQ(status.getUInt("sectorsDone"), doneAtSave);
    world.generateRegion(RectI(0, 0, 256, 256));
    world.updateConversions();
    EXPECT_EQ(world.conversionStatus(String("save")).getUInt("sectorsDone"), doneAtSave);
  }
  {
    WorldServer world(File::open(path, IOMode::ReadWrite));
    world.setConversionConfig(enabledConfig());
    EXPECT_EQ(world.conversionStatus(String("save")).getUInt("sectorsDone"), doneAtSave);
    // re-queue on load (what the mod does) is a no-op
    EXPECT_FALSE(world.queueConversion(iceToWater("save")).isValid());
    EXPECT_EQ(world.conversionState().jobs.size(), 1u);
    world.generateRegion(RectI(0, 0, 256, 256));
    drain(world);
    auto status = world.conversionStatus(String("save"));
    EXPECT_EQ(status.getString("status"), "complete");
    EXPECT_EQ(status.getUInt("sectorsDone"), 64u);
    EXPECT_EQ(countForeground(world, RectI(0, 0, 256, 256), ice), 0u);
    EXPECT_EQ(status.getUInt("tilesChanged"), 256u * 256u);
  }
  {
    // complete job survives as a record, without its bitset
    WorldServer world(File::open(path, IOMode::ReadWrite));
    auto job = world.conversionState().job("save");
    ASSERT_TRUE(job);
    EXPECT_EQ(job->status, WorldConversionStatus::Complete);
    EXPECT_TRUE(job->done.empty());
  }
  File::remove(path);
}

TEST(Sb2WorldConversionTest, StateVersionAndBrokenSpec) {
  Vec2U size(256, 256);
  EXPECT_THROW(WorldConversionState::fromJson(JsonObject{{"version", 2}, {"jobs", JsonArray()}}, size, 0, 16), WorldConversionException);
  EXPECT_TRUE(WorldConversionState::fromJson(Json(), size, 0, 16).jobs.empty());

  WorldConversionState state;
  state.jobs.append(WorldConversionJob::create(iceToWater("a"), 1, size, 0, 16));
  state.jobs[0].markDone(Vec2S(1, 1));
  state.nextSeq = 2;
  auto json = state.toJson();
  auto loaded = WorldConversionState::fromJson(json, size, 0, 16);
  ASSERT_EQ(loaded.jobs.size(), 1u);
  EXPECT_TRUE(loaded.jobs[0].isDone(Vec2S(1, 1)));
  EXPECT_FALSE(loaded.jobs[0].isDone(Vec2S(0, 1)));
  EXPECT_EQ(loaded.jobs[0].sectorsDone, 1u);
  EXPECT_EQ(loaded.nextSeq, 2u);

  // a name that no longer resolves: error state, progress kept, loud
  auto jobs = json.getArray("jobs");
  jobs[0] = jobs[0].set("spec", jobs[0].get("spec").set("liquids", JsonObject{{"sb2_removed_liquid", "water"}}));
  auto broken = WorldConversionState::fromJson(json.set("jobs", jobs), size, 0, 16);
  EXPECT_EQ(broken.jobs[0].status, WorldConversionStatus::Error);
  EXPECT_TRUE(broken.jobs[0].error->contains("sb2_removed_liquid"));
  EXPECT_TRUE(broken.jobs[0].isDone(Vec2S(1, 1)));
  EXPECT_FALSE(broken.anyActive());
  // round trip of the broken job keeps it for when the asset comes back
  auto again = WorldConversionState::fromJson(broken.toJson(), size, 0, 16);
  EXPECT_EQ(again.jobs[0].status, WorldConversionStatus::Error);
  EXPECT_TRUE(again.jobs[0].isDone(Vec2S(1, 1)));

  // world size changed: error
  auto resized = WorldConversionState::fromJson(json, Vec2U(512, 256), 0, 16);
  EXPECT_EQ(resized.jobs[0].status, WorldConversionStatus::Error);
}

TEST(Sb2WorldConversionTest, CancelAndIdempotentQueue) {
  auto ice = material("ice");
  WorldServer world(Vec2U(256, 256), File::ephemeralFile());
  world.generateRegion(RectI(0, 0, 256, 256));
  fillNatural(world, RectI(0, 0, 256, 256), ice, ice);
  world.setConversionConfig(enabledConfig(1024));

  EXPECT_FALSE(world.queueConversion(iceToWater("c")).isValid());
  EXPECT_FALSE(world.queueConversion(iceToWater("c")).isValid());
  EXPECT_EQ(world.conversionState().jobs.size(), 1u);
  auto clash = world.queueConversion(iceToWater("c", "surface"));
  ASSERT_TRUE(clash.isValid());
  EXPECT_TRUE(clash->contains("already used"));

  world.updateConversions();
  world.updateConversions();
  EXPECT_EQ(world.conversionStatus(String("c")).getUInt("sectorsDone"), 2u);
  EXPECT_TRUE(world.cancelConversion("c"));
  EXPECT_FALSE(world.cancelConversion("c"));
  EXPECT_TRUE(world.conversionStatus(String("c")).isNull());
  for (int i = 0; i < 10; ++i)
    world.updateConversions();
  EXPECT_EQ(countForeground(world, RectI(0, 0, 256, 256), ice), 256u * 256u - 2u * 1024u);

  // the id can be used again after a cancel
  EXPECT_FALSE(world.queueConversion(iceToWater("c", "surface")).isValid());
  auto status = world.conversionStatus(String("c"));
  EXPECT_EQ(status.getUInt("seq"), 2u);

  // max_jobs: complete jobs are forgotten first, active ones refuse
  auto config = enabledConfig();
  config.maxJobs = 2;
  world.setConversionConfig(config);
  EXPECT_FALSE(world.queueConversion(JsonObject{{"id", "d"}, {"liquids", JsonObject{{"poison", "water"}}}}).isValid());
  auto full = world.queueConversion(JsonObject{{"id", "e"}, {"liquids", JsonObject{{"poison", "water"}}}});
  ASSERT_TRUE(full.isValid());
  EXPECT_TRUE(full->contains("too many"));
  drain(world);
  EXPECT_FALSE(world.queueConversion(JsonObject{{"id", "e"}, {"liquids", JsonObject{{"poison", "water"}}}}).isValid());
  EXPECT_EQ(world.conversionState().jobs.size(), 2u);
}

TEST(Sb2WorldConversionTest, ReapplyBiomeFilter) {
  auto ice = material("ice");
  WorldServer world(Vec2U(256, 256), File::ephemeralFile());
  ServerTile player;
  player.dungeonId = ConstructionDungeonId;
  ServerTile natural;
  ServerTile dungeon;
  dungeon.dungeonId = 9;
  world.setTileProtection(DungeonId(9), true);

  EXPECT_FALSE(world.conversionKeepsTile(player));
  world.setConversionConfig(enabledConfig());
  EXPECT_TRUE(world.conversionKeepsTile(player));
  EXPECT_TRUE(world.conversionKeepsTile(dungeon));
  EXPECT_FALSE(world.conversionKeepsTile(natural));
  auto config = enabledConfig();
  config.reapplyBiomeFilter = false;
  world.setConversionConfig(config);
  EXPECT_FALSE(world.conversionKeepsTile(player));
  (void)ice;
}

TEST(Sb2WorldConversionTest, ReapplyBiomeKeepsPlayerBlocks) {
  // End to end through the vanilla terraform path (addBiomeRegion ->
  // triggerTerraformSector -> reapplyBiome) on a generated garden world.
  uint64_t seed = 4711;
  auto parameters = generateTerrestrialWorldParameters("garden", "small", seed);
  auto worldTemplate = make_shared<WorldTemplate>(parameters, SkyParameters(), seed);
  WorldServer world(worldTemplate, File::ephemeralFile());
  world.setConversionConfig(enabledConfig());

  int x = 100;
  int surface = (int)worldTemplate->surfaceLevel();
  RectI column(x - 40, surface - 60, x + 40, surface + 40);
  world.generateRegion(column);
  auto oldBiome = worldTemplate->blockBiome(x, surface - 20);
  ASSERT_TRUE((bool)oldBiome);

  // find natural main block tiles near the surface, make one player built
  Maybe<Vec2I> playerTile, naturalTile;
  for (int y = surface - 40; y < surface + 20 && !(playerTile && naturalTile); ++y) {
    for (int dx = -10; dx <= 10; ++dx) {
      Vec2I pos(x + dx, y);
      auto const& tile = world.getServerTile(pos);
      if (tile.foreground != oldBiome->mainBlock || tile.blockBiomeIndex != worldTemplate->blockBiomeIndex(pos[0], pos[1]))
        continue;
      if (!playerTile)
        playerTile = pos;
      else if (!naturalTile && pos != *playerTile)
        naturalTile = pos;
    }
  }
  ASSERT_TRUE(playerTile && naturalTile) << "no natural main block near the surface";
  world.modifyServerTile(*playerTile)->dungeonId = ConstructionDungeonId;
  MaterialId playerMaterial = world.getServerTile(*playerTile).foreground;

  String newBiome = oldBiome->baseName == "desert" ? "snow" : "desert";
  world.addBiomeRegion(Vec2I(x, surface), newBiome, "largeClumps", 200);
  world.generateRegion(column);

  auto const& kept = world.getServerTile(*playerTile);
  auto const& changed = world.getServerTile(*naturalTile);
  if (changed.foreground == oldBiome->mainBlock)
    GTEST_SKIP() << "the new biome did not reach the probe tiles";
  EXPECT_EQ(kept.foreground, playerMaterial);
}

TEST(Sb2WorldConversionTest, MeasuredCost) {
  // 1024 x 512 world (32 x 16 = 512 sectors), every tile natural ice with an
  // ice background.  Prints the cost per sector and per tick.
  auto ice = material("ice");
  auto measure = [&](Json spec, bool worldUpdate, String const& label) {
    WorldServer world(Vec2U(1024, 512), File::ephemeralFile());
    world.generateRegion(RectI(0, 0, 1024, 512));
    fillNatural(world, RectI(0, 0, 1024, 512), ice, ice);
    world.setConversionConfig(enabledConfig(4096));
    EXPECT_FALSE(world.queueConversion(spec).isValid());

    double maxMicros = 0.0, totalMicros = 0.0;
    size_t ticks = 0, sectors = 0, tiles = 0, changed = 0;
    while (world.conversionStatus({}).getUInt("queuedSectors") > 0 && ticks < 1000) {
      // world.update also drains the falling block and liquid wake sets, as
      // in a running game
      if (worldUpdate)
        world.update(1.0f / 60.0f);
      else
        world.updateConversions();
      auto const& tick = world.lastConversionTick();
      maxMicros = std::max(maxMicros, tick.micros);
      totalMicros += tick.micros;
      sectors += tick.sectors;
      tiles += tick.tiles;
      changed += tick.changed;
      ++ticks;
    }
    EXPECT_EQ(sectors, 512u);
    EXPECT_EQ(world.conversionStatus(spec.getString("id")).getString("status"), "complete");
    std::cout << strf("[F48 cost] {}: {} sectors, {} tiles, {} changed, {} ticks; per tick avg {:.0f} us, max {:.0f} us; per sector {:.1f} us",
        label, sectors, tiles, changed, ticks, totalMicros / ticks, maxMicros, totalMicros / sectors) << std::endl;

    // a second job over the converted world: scan cost only
    EXPECT_FALSE(world.queueConversion(JsonObject{{"id", "scan"}, {"liquids", JsonObject{{"poison", "water"}}}}).isValid());
    totalMicros = 0.0;
    maxMicros = 0.0;
    ticks = 0;
    while (world.conversionStatus({}).getUInt("queuedSectors") > 0) {
      world.updateConversions();
      totalMicros += world.lastConversionTick().micros;
      maxMicros = std::max(maxMicros, world.lastConversionTick().micros);
      ++ticks;
    }
    std::cout << strf("[F48 cost] {}, scan of a converted world: per tick avg {:.0f} us, max {:.0f} us over {} ticks, per sector {:.1f} us",
        label, totalMicros / ticks, maxMicros, ticks, totalMicros / 512) << std::endl;

    // nothing queued: nothing to do
    world.updateConversions();
    EXPECT_EQ(world.lastConversionTick().sectors, 0u);
  };

  // ice -> dirt through world.update (agents drained every tick)
  measure(JsonObject{{"id", "dirt"}, {"materials", JsonObject{{"ice", "dirt"}}}}, true, "ice->dirt, world.update");
  // ice -> water through the pass alone (wake sets grow, worst case)
  measure(iceToWater("water"), false, "ice->water, updateConversions only");
  measure(iceToWater("water2"), true, "ice->water, world.update");
}
