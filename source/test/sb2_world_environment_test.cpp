// sb2: F47 runtime world environment tests (config, effect validation,
// persisted state, WorldServer edits, client packet, save and reload,
// celestial mirror).

#include "StarWorldEnvironment.hpp"
#include "StarWorldServer.hpp"
#include "StarWorldTemplate.hpp"
#include "StarSkyParameters.hpp"
#include "StarBiomeDatabase.hpp"
#include "StarStatusEffectDatabase.hpp"
#include "StarCelestialParameters.hpp"
#include "StarJsonExtra.hpp"
#include "StarRoot.hpp"
#include "StarAssets.hpp"
#include "StarFile.hpp"
#include "StarTime.hpp"

#include "gtest/gtest.h"

using namespace Star;

namespace {

uint64_t const Seed = 4711;

WorldTemplatePtr makeTerrestrialTemplate(String const& type) {
  auto parameters = generateTerrestrialWorldParameters(type, "small", Seed);
  return make_shared<WorldTemplate>(parameters, SkyParameters(), Seed);
}

WorldEnvironmentConfig enabledConfig() {
  WorldEnvironmentConfig config;
  config.enabled = true;
  return config;
}

// Two unique effects every vanilla asset set has.
StringList knownEffects() {
  auto db = Root::singleton().statusEffectDatabase();
  StringList result;
  for (auto name : {"biomecold", "biomeheat", "biomeradiation"}) {
    if (db->isUniqueEffect(name))
      result.append(name);
  }
  return result;
}

Json poolJson(WeatherPool const& pool) {
  return jsonFromWeightedPool<String>(pool);
}

}

TEST(Sb2WorldEnvironmentTest, ConfigDefaultsAndValidation) {
  auto config = WorldEnvironmentConfig::fromJson(Json());
  EXPECT_FALSE(config.enabled);
  EXPECT_TRUE(config.mirrorToCelestial);
  EXPECT_EQ(config.maxEffects, 32u);
  EXPECT_EQ(config.celestialFlagPrefix, "sb2_");

  EXPECT_THROW(WorldEnvironmentConfig::fromJson(JsonObject{{"schema_version", 2}}), WorldEnvironmentException);
  EXPECT_THROW(WorldEnvironmentConfig::fromJson(JsonObject{{"max_effects", -1}}), WorldEnvironmentException);
  EXPECT_THROW(WorldEnvironmentConfig::fromJson(JsonObject{{"celestial_flag_prefix", ""}}), WorldEnvironmentException);
  EXPECT_TRUE(WorldEnvironmentConfig::fromJson(JsonObject{{"enabled", true}}).enabled);
}

TEST(Sb2WorldEnvironmentTest, ForkAssetsKeepEnvironmentOff) {
  auto assets = Root::singleton().assets();
  auto config = WorldEnvironmentConfig::fromJson(assets->json("/configs/sb2_environment.config"));
  EXPECT_FALSE(config.enabled);

  WorldServer world(makeTerrestrialTemplate("garden"), File::ephemeralFile());
  EXPECT_FALSE(world.environmentConfig().enabled);
  auto before = world.worldTemplate()->worldParameters()->airless;
  auto error = world.setAirless(!before);
  ASSERT_TRUE(error.isValid());
  EXPECT_TRUE(error->contains("disabled"));
  EXPECT_EQ(world.worldTemplate()->worldParameters()->airless, before);
  EXPECT_FALSE(world.environmentState().modified());
  EXPECT_FALSE(world.pullEnvironmentMirror().isValid());
  EXPECT_FALSE(world.environmentParameters().getBool("enabled"));
}

TEST(Sb2WorldEnvironmentTest, CheckEffects) {
  auto known = [](String const& name) { return name.beginsWith("ok"); };
  StringList effects = {"ok1", "ok2", "ok1"};
  EXPECT_FALSE(WorldEnvironment::checkEffects(effects, 8, known).isValid());
  EXPECT_EQ(effects, StringList({"ok1", "ok2"}));

  StringList unknown = {"ok1", "nope"};
  auto error = WorldEnvironment::checkEffects(unknown, 8, known);
  ASSERT_TRUE(error.isValid());
  EXPECT_TRUE(error->contains("nope"));

  StringList tooMany = {"ok1", "ok2", "ok3"};
  EXPECT_TRUE(WorldEnvironment::checkEffects(tooMany, 2, known).isValid());

  StringList empty;
  EXPECT_FALSE(WorldEnvironment::checkEffects(empty, 0, known).isValid());
}

TEST(Sb2WorldEnvironmentTest, StateRoundTrip) {
  WorldEnvironmentState state;
  EXPECT_FALSE(state.modified());
  WeatherPool rainPool;
  rainPool.add(1.0, "rain");
  WorldEnvironmentFields original;
  original.environmentStatusEffects = {"a", "b"};
  original.airless = true;
  original.weatherPool = rainPool;
  original.weatherBiome = String("desert");
  state.original = original;
  state.weatherBiome = String("garden");
  state.celestialFlags["sb2_stabilized"] = true;
  state.celestialFlags["sb2_gone"] = Json();

  auto loaded = WorldEnvironmentState::fromJson(state.toJson());
  ASSERT_TRUE(loaded.original.isValid());
  EXPECT_EQ(loaded.original->environmentStatusEffects, StringList({"a", "b"}));
  EXPECT_TRUE(loaded.original->airless);
  EXPECT_EQ(poolJson(loaded.original->weatherPool), poolJson(rainPool));
  EXPECT_EQ(loaded.original->weatherBiome, Maybe<String>(String("desert")));
  EXPECT_EQ(loaded.weatherBiome, Maybe<String>(String("garden")));
  EXPECT_EQ(loaded.celestialFlags.get("sb2_stabilized"), Json(true));
  EXPECT_TRUE(loaded.celestialFlags.contains("sb2_gone"));
  EXPECT_TRUE(loaded.modified());

  WorldEnvironmentState onlyRemovedFlag;
  onlyRemovedFlag.celestialFlags["sb2_gone"] = Json();
  EXPECT_FALSE(onlyRemovedFlag.modified());

  EXPECT_THROW(WorldEnvironmentState::fromJson(JsonObject{{"version", 2}}), WorldEnvironmentException);
  EXPECT_FALSE(WorldEnvironmentState::fromJson(Json()).modified());
}

TEST(Sb2WorldEnvironmentTest, WorldServerEdits) {
  auto effects = knownEffects();
  ASSERT_GE(effects.size(), 2u) << "vanilla biome status effects missing from the test assets";

  WorldServer world(makeTerrestrialTemplate("garden"), File::ephemeralFile());
  world.setEnvironmentConfig(enabledConfig());
  auto initial = WorldEnvironmentFields::capture(*world.worldTemplate()->worldParameters());
  Vec2F probe(10, 10);

  // status effects, unknown name refused without change
  EXPECT_FALSE(world.setEnvironmentStatusEffects({effects[0], effects[1]}).isValid());
  EXPECT_EQ(world.worldTemplate()->worldParameters()->environmentStatusEffects, StringList({effects[0], effects[1]}));
  EXPECT_EQ(world.environmentStatusEffects(probe), StringList({effects[0], effects[1]}));
  auto error = world.setEnvironmentStatusEffects({effects[0], "sb2_no_such_effect"});
  ASSERT_TRUE(error.isValid());
  EXPECT_TRUE(error->contains("sb2_no_such_effect"));
  EXPECT_EQ(world.worldTemplate()->worldParameters()->environmentStatusEffects, StringList({effects[0], effects[1]}));

  // the original is the state before the first change
  ASSERT_TRUE(world.environmentState().original.isValid());
  EXPECT_EQ(world.environmentState().original->environmentStatusEffects, initial.environmentStatusEffects);
  EXPECT_EQ(world.environmentState().original->airless, initial.airless);

  // airless drives breathable and the sky type
  EXPECT_FALSE(world.setAirless(true).isValid());
  EXPECT_FALSE(world.breathable(probe));
  EXPECT_EQ(world.worldTemplate()->skyParameters().skyType, SkyType::Atmosphereless);
  EXPECT_FALSE(world.setAirless(false).isValid());
  EXPECT_TRUE(world.breathable(probe));
  EXPECT_EQ(world.worldTemplate()->skyParameters().skyType, SkyType::Atmospheric);

  // weather pool from another biome, unknown biome refused
  auto biomeDatabase = Root::singleton().biomeDatabase();
  auto desertPool = biomeDatabase->biomeWeathers("desert", world.worldTemplate()->worldSeed(), world.worldTemplate()->threatLevel());
  EXPECT_FALSE(world.setWeatherFromBiome(String("desert")).isValid());
  EXPECT_EQ(poolJson(world.worldTemplate()->worldParameters()->weatherPool), poolJson(desertPool));
  ASSERT_NE(world.worldTemplate()->weatherDomain("surface"), nullptr);
  EXPECT_EQ(poolJson(world.worldTemplate()->weatherDomain("surface")->pool), poolJson(desertPool));
  EXPECT_EQ(world.environmentParameters().getString("weatherBiome"), "desert");
  EXPECT_TRUE(world.setWeatherFromBiome(String("sb2_no_such_biome")).isValid());
  EXPECT_EQ(poolJson(world.worldTemplate()->worldParameters()->weatherPool), poolJson(desertPool));
  // the server weather of the surface domain was rebuilt from the new pool
  StringList desertNames;
  for (auto const& item : desertPool.items())
    desertNames.append(item.second);
  EXPECT_EQ(world.weatherList(), desertNames);
  for (int i = 0; i < 5; ++i)
    world.update(1.0f / 60.0f);
  EXPECT_FALSE(world.setWeatherFromBiome({}).isValid());
  EXPECT_EQ(poolJson(world.worldTemplate()->worldParameters()->weatherPool), poolJson(initial.weatherPool));

  // Lua view
  auto view = world.environmentParameters();
  EXPECT_TRUE(view.getBool("enabled"));
  EXPECT_TRUE(view.getBool("modified"));
  EXPECT_EQ(view.getString("type"), "TerrestrialWorldParameters");
  EXPECT_EQ(view.getString("primaryBiome"), as<TerrestrialWorldParameters>(world.worldTemplate()->worldParameters())->primaryBiome);
  EXPECT_TRUE(view.contains("original"));

  // celestial flags need the prefix
  EXPECT_TRUE(world.setCelestialFlag("stabilized", true).isValid());
  EXPECT_FALSE(world.setCelestialFlag("sb2_stabilized", true).isValid());

  // reset restores exactly the original and forgets it; flags stay
  EXPECT_FALSE(world.resetEnvironment().isValid());
  auto restored = world.worldTemplate()->worldParameters();
  EXPECT_EQ(restored->environmentStatusEffects, initial.environmentStatusEffects);
  EXPECT_EQ(restored->airless, initial.airless);
  EXPECT_EQ(poolJson(restored->weatherPool), poolJson(initial.weatherPool));
  EXPECT_FALSE(world.environmentState().original.isValid());
  EXPECT_EQ(world.environmentState().celestialFlags.get("sb2_stabilized"), Json(true));
}

TEST(Sb2WorldEnvironmentTest, ClientsGetWorldParametersUpdate) {
  auto effects = knownEffects();
  ASSERT_FALSE(effects.empty());
  WorldServer world(makeTerrestrialTemplate("garden"), File::ephemeralFile());
  world.setEnvironmentConfig(enabledConfig());
  ConnectionId client = 7;
  ASSERT_TRUE(world.addClient(client, SpawnTargetX(10.0f), true));
  world.getOutgoingPackets(client);

  EXPECT_FALSE(world.setEnvironmentStatusEffects({effects[0]}).isValid());
  bool found = false;
  for (auto const& packet : world.getOutgoingPackets(client)) {
    if (auto update = as<WorldParametersUpdatePacket>(packet)) {
      auto parameters = netLoadVisitableWorldParameters(update->parametersData);
      ASSERT_TRUE((bool)parameters);
      EXPECT_EQ(parameters->environmentStatusEffects, StringList({effects[0]}));
      found = true;
    }
  }
  EXPECT_TRUE(found);

  // no change, no packet
  EXPECT_FALSE(world.setEnvironmentStatusEffects({effects[0]}).isValid());
  for (auto const& packet : world.getOutgoingPackets(client))
    EXPECT_FALSE((bool)as<WorldParametersUpdatePacket>(packet));
  world.removeClient(client);
}

TEST(Sb2WorldEnvironmentTest, SurvivesSaveAndReload) {
  auto effects = knownEffects();
  ASSERT_FALSE(effects.empty());
  String path = File::temporaryFileName();
  StringList initialEffects;
  bool initialAirless;
  {
    WorldServer world(makeTerrestrialTemplate("garden"), File::open(path, IOMode::ReadWrite | IOMode::Truncate));
    world.setEnvironmentConfig(enabledConfig());
    initialEffects = world.worldTemplate()->worldParameters()->environmentStatusEffects;
    initialAirless = world.worldTemplate()->worldParameters()->airless;
    EXPECT_FALSE(world.setEnvironmentStatusEffects({effects[0]}).isValid());
    EXPECT_FALSE(world.setAirless(!initialAirless).isValid());
    EXPECT_FALSE(world.setCelestialFlag("sb2_stabilized", true).isValid());
    EXPECT_TRUE(world.pullEnvironmentMirror().isValid());
    EXPECT_FALSE(world.pullEnvironmentMirror().isValid());
  }
  {
    WorldServer world(File::open(path, IOMode::ReadWrite));
    auto parameters = world.worldTemplate()->worldParameters();
    ASSERT_TRUE((bool)parameters);
    EXPECT_EQ(parameters->environmentStatusEffects, StringList({effects[0]}));
    EXPECT_EQ(parameters->airless, !initialAirless);
    ASSERT_TRUE(world.environmentState().original.isValid());
    EXPECT_EQ(world.environmentState().original->environmentStatusEffects, initialEffects);
    EXPECT_EQ(world.environmentState().original->airless, initialAirless);

    // the fork ships disabled: the loaded world keeps its last state, no
    // mirror is sent until the mod enables the feature
    EXPECT_FALSE(world.pullEnvironmentMirror().isValid());
  }
  {
    WorldServer world(File::open(path, IOMode::ReadWrite));
    world.setEnvironmentConfig(enabledConfig());
    // re-mirrored after every load
    auto mirror = world.pullEnvironmentMirror();
    ASSERT_TRUE(mirror.isValid());
    EXPECT_EQ(mirror->get("celestialFlags").get("sb2_stabilized"), Json(true));
    EXPECT_FALSE(world.resetEnvironment().isValid());
    EXPECT_EQ(world.worldTemplate()->worldParameters()->environmentStatusEffects, initialEffects);
  }
  File::remove(path);
}

TEST(Sb2WorldEnvironmentTest, CelestialMirror) {
  auto effects = knownEffects();
  ASSERT_FALSE(effects.empty());
  WorldServer world(makeTerrestrialTemplate("garden"), File::ephemeralFile());
  world.setEnvironmentConfig(enabledConfig());
  EXPECT_FALSE(world.pullEnvironmentMirror().isValid());

  EXPECT_FALSE(world.setEnvironmentStatusEffects({effects[0]}).isValid());
  EXPECT_FALSE(world.setAirless(true).isValid());
  EXPECT_FALSE(world.setCelestialFlag("sb2_stabilized", true).isValid());
  auto mirror = world.pullEnvironmentMirror();
  ASSERT_TRUE(mirror.isValid());

  CelestialParameters celestial(CelestialCoordinate(), Seed, "Test", JsonObject{{"worldType", "Terrestrial"}, {"worldSize", "small"}, {"terrestrialType", JsonArray{"garden"}}});
  ASSERT_TRUE((bool)celestial.visitableParameters());
  ASSERT_TRUE(WorldEnvironment::applyMirror(celestial, *mirror));
  EXPECT_EQ(celestial.visitableParameters()->environmentStatusEffects, StringList({effects[0]}));
  EXPECT_TRUE(celestial.visitableParameters()->airless);
  EXPECT_EQ(celestial.getParameter("sb2_stabilized"), Json(true));
  EXPECT_EQ(celestial.getParameter("worldType"), Json("Terrestrial"));

  // the celestial entry survives its disk and net stores
  CelestialParameters fromDisk(celestial.diskStore());
  EXPECT_EQ(fromDisk.visitableParameters()->environmentStatusEffects, StringList({effects[0]}));
  EXPECT_EQ(fromDisk.getParameter("sb2_stabilized"), Json(true));
  CelestialParameters fromNet(celestial.netStore());
  EXPECT_TRUE(fromNet.visitableParameters()->airless);

  // removing a flag removes it from the celestial entry
  EXPECT_FALSE(world.setCelestialFlag("sb2_stabilized", Json()).isValid());
  ASSERT_TRUE(WorldEnvironment::applyMirror(celestial, *world.pullEnvironmentMirror()));
  EXPECT_TRUE(celestial.getParameter("sb2_stabilized").isNull());

  // other world type: refused, nothing changed
  CelestialParameters asteroids(CelestialCoordinate(), Seed, "Rocks", JsonObject{{"worldType", "Asteroids"}});
  auto before = asteroids.visitableParameters()->environmentStatusEffects;
  EXPECT_FALSE(WorldEnvironment::applyMirror(asteroids, *mirror));
  EXPECT_EQ(asteroids.visitableParameters()->environmentStatusEffects, before);

  // setPlanetType makes the conversion final and mirrors the new environment
  EXPECT_FALSE(world.setAirless(false).isValid());
  world.pullEnvironmentMirror();
  ASSERT_TRUE(world.environmentState().original.isValid());
  // setPlanetType rebuilds the sky from the reference clock the universe
  // normally provides
  world.setReferenceClock(make_shared<Clock>());
  world.setPlanetType("desert", "desert");
  EXPECT_FALSE(world.environmentState().original.isValid());
  auto converted = world.pullEnvironmentMirror();
  ASSERT_TRUE(converted.isValid());
  EXPECT_EQ(converted->getString("primaryBiome"), "desert");
  EXPECT_TRUE(converted->getArray("environmentStatusEffects").empty());
}

