// sb2: F18 - tests for the pure script timing aggregation (Sb2ScriptStats).

#include "StarSb2ScriptTiming.hpp"

#include "gtest/gtest.h"

using namespace Star;

namespace {
  Sb2ScriptStats::EntityInfo info(String type, String name, String scripts) {
    return Sb2ScriptStats::EntityInfo{std::move(type), std::move(name), std::move(scripts)};
  }
}

TEST(Sb2ScriptTimingTest, PercentileNearestRank) {
  List<double> empty;
  EXPECT_EQ(Sb2ScriptStats::percentile(empty, 50), 0.0);

  List<double> one = {7.0};
  EXPECT_EQ(Sb2ScriptStats::percentile(one, 0), 7.0);
  EXPECT_EQ(Sb2ScriptStats::percentile(one, 99), 7.0);

  List<double> hundred;
  for (int i = 1; i <= 100; ++i)
    hundred.append(i);
  EXPECT_EQ(Sb2ScriptStats::percentile(hundred, 50), 50.0);
  EXPECT_EQ(Sb2ScriptStats::percentile(hundred, 95), 95.0);
  EXPECT_EQ(Sb2ScriptStats::percentile(hundred, 99), 99.0);
  EXPECT_EQ(Sb2ScriptStats::percentile(hundred, 100), 100.0);
  EXPECT_EQ(Sb2ScriptStats::percentile(hundred, 0), 1.0);

  List<double> ten = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
  EXPECT_EQ(Sb2ScriptStats::percentile(ten, 50), 5.0);
  EXPECT_EQ(Sb2ScriptStats::percentile(ten, 95), 10.0);
  EXPECT_EQ(Sb2ScriptStats::percentile(ten, 99), 10.0);
}

TEST(Sb2ScriptTimingTest, AggregatesPerPathAndEntity) {
  Sb2ScriptStats stats(10.0);
  String world = "ClientShipWorld:abc";

  // two conduits sharing a script path, one battery
  stats.setInfo(world, 1, 100, info("object", "fu_conduit", "/scripts/fupower.lua,/objects/conduit.lua"));
  stats.setInfo(world, 2, 200, info("object", "fu_conduit", "/scripts/fupower.lua,/objects/conduit.lua"));
  stats.setInfo(world, 3, 300, info("object", "isn_battery", "/scripts/fupower.lua,/objects/battery.lua"));

  double t = 1000.0;
  for (int tick = 0; tick < 60; ++tick) {
    double now = t + tick / 60.0;
    stats.addTick(world, now);
    stats.addSample(world, 1, now, 10.0);
    stats.addSample(world, 2, now, 30.0);
    stats.addSample(world, 3, now, 100.0);
    stats.addScriptedCall(world, 3, now, 5.0);
    stats.addScriptedCall(world, 3, now, 5.0);
  }
  double now = t + 59.0 / 60.0;

  auto report = stats.report(now);
  ASSERT_EQ(report.worlds.size(), 1u);
  auto const& w = report.worlds[0];
  EXPECT_EQ(w.ticks, 60u);
  EXPECT_EQ(w.updates, 180u);
  EXPECT_NEAR(w.totalMs, 60 * 140.0 / 1000.0, 1e-6);
  EXPECT_NEAR(w.msPerTick, 0.14, 1e-6);
  EXPECT_EQ(w.scriptedCalls, 120u);
  EXPECT_NEAR(w.scriptedCallsPerSecond, 12.0, 1e-6);

  ASSERT_EQ(report.paths.size(), 2u);
  // battery: 6 ms total, conduits: 2.4 ms total
  EXPECT_EQ(report.paths[0].scripts, "/scripts/fupower.lua,/objects/battery.lua");
  EXPECT_NEAR(report.paths[0].totalMs, 6.0, 1e-6);
  EXPECT_NEAR(report.paths[0].msPerTick, 0.1, 1e-6);
  EXPECT_EQ(report.paths[0].scriptedCalls, 120u);
  EXPECT_NEAR(report.paths[0].scriptedCallMs, 0.6, 1e-6);

  auto const& conduits = report.paths[1];
  EXPECT_EQ(conduits.type, "object");
  EXPECT_EQ(conduits.entities, 2u);
  EXPECT_EQ(conduits.updates, 120u);
  EXPECT_NEAR(conduits.totalMs, 2.4, 1e-6);
  EXPECT_NEAR(conduits.msPerTick, 0.04, 1e-6);
  EXPECT_EQ(conduits.p50Us, 10.0);
  EXPECT_EQ(conduits.p95Us, 30.0);
  EXPECT_EQ(conduits.p99Us, 30.0);
  EXPECT_EQ(conduits.maxUs, 30.0);

  ASSERT_EQ(report.entities.size(), 3u);
  EXPECT_EQ(report.entities[0].entityId, 3);
  EXPECT_EQ(report.entities[0].info.name, "isn_battery");
  EXPECT_EQ(report.entities[1].entityId, 2);
  EXPECT_EQ(report.entities[2].entityId, 1);
  EXPECT_EQ(report.entities[2].p99Us, 10.0);

  auto top = stats.report(now, 1, 2);
  EXPECT_EQ(top.paths.size(), 1u);
  EXPECT_EQ(top.entities.size(), 2u);
}

TEST(Sb2ScriptTimingTest, RollingWindowDropsOldSamples) {
  Sb2ScriptStats stats(10.0);
  String world = "w";
  stats.setInfo(world, 5, 1, info("npc", "villager", "/npcs/bmain.lua"));

  for (int s = 0; s < 30; ++s) {
    stats.addTick(world, 100.0 + s);
    stats.addSample(world, 5, 100.0 + s, s < 15 ? 1000.0 : 1.0);
  }
  auto report = stats.report(129.0);
  ASSERT_EQ(report.entities.size(), 1u);
  // window [119, 129] keeps 11 samples, all of the cheap kind
  EXPECT_EQ(report.entities[0].updates, 11u);
  EXPECT_EQ(report.entities[0].maxUs, 1.0);
  ASSERT_EQ(report.worlds.size(), 1u);
  EXPECT_LE(report.worlds[0].ticks, 11u);
  EXPECT_GE(report.worlds[0].ticks, 10u);

  // long after: entity is swept, report is empty
  for (int s = 0; s < 25; ++s)
    stats.addTick(world, 200.0 + s);
  auto later = stats.report(224.0);
  EXPECT_TRUE(later.entities.empty());
  EXPECT_TRUE(later.paths.empty());
}

TEST(Sb2ScriptTimingTest, SampleCapAndEntityIdReuse) {
  Sb2ScriptStats stats(10.0, 8);
  String world = "w";
  stats.setInfo(world, 9, 1, info("monster", "poptop", "/monsters/a.lua"));
  for (int i = 0; i < 20; ++i)
    stats.addSample(world, 9, 50.0 + i * 0.01, i);
  auto report = stats.report(50.5);
  ASSERT_EQ(report.entities.size(), 1u);
  EXPECT_EQ(report.entities[0].updates, 8u);
  EXPECT_EQ(report.entities[0].p50Us, 15.0);

  EXPECT_FALSE(stats.needsInfo(world, 9, 1));
  EXPECT_TRUE(stats.needsInfo(world, 9, 2));
  EXPECT_TRUE(stats.needsInfo(world, 10, 1));
  EXPECT_TRUE(stats.needsInfo("other", 9, 1));

  // same id, new entity instance: old samples dropped
  stats.setInfo(world, 9, 2, info("stagehand", "sb2_agent", "/stagehands/sb2.lua"));
  auto fresh = stats.report(50.5);
  EXPECT_TRUE(fresh.entities.empty());

  stats.addSample(world, 9, 50.4, 3.0);
  fresh = stats.report(50.5);
  ASSERT_EQ(fresh.entities.size(), 1u);
  EXPECT_EQ(fresh.entities[0].info.type, "stagehand");

  stats.reset();
  EXPECT_TRUE(stats.report(50.5).worlds.empty());
}

TEST(Sb2ScriptTimingTest, UndescribedCallTargetAndOutputs) {
  Sb2ScriptStats stats(10.0);
  stats.addTick("w", 10.0);
  stats.addScriptedCall("w", 42, 10.0, 250.0);
  auto report = stats.report(10.5);
  ASSERT_EQ(report.entities.size(), 1u);
  EXPECT_EQ(report.entities[0].info.type, "unknown");
  EXPECT_EQ(report.entities[0].updates, 0u);
  EXPECT_EQ(report.entities[0].scriptedCalls, 1u);
  EXPECT_NEAR(report.entities[0].scriptedCallMs, 0.25, 1e-9);

  Json json = Sb2ScriptStats::reportToJson(report);
  EXPECT_EQ(json.getInt("version"), 1);
  EXPECT_EQ(json.getArray("entities").size(), 1u);
  EXPECT_EQ(json.getArray("paths").size(), 1u);

  String csv = Sb2ScriptStats::reportToPathsCsv(report);
  EXPECT_TRUE(csv.beginsWith("type,scripts,"));
  std::string csvUtf8 = csv.utf8();
  EXPECT_EQ(std::count(csvUtf8.begin(), csvUtf8.end(), '\n'), 2); // header + one path

  String text = Sb2ScriptStats::reportToText(report);
  EXPECT_TRUE(text.contains("Top 1 script paths"));

  Sb2ScriptStats empty;
  EXPECT_TRUE(Sb2ScriptStats::reportToText(empty.report(0.0)).contains("no samples"));
}

