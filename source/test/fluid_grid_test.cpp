// sb2: F19 native fluid network tests (adjacency graph, one fluid per
// network, pressure, throughput, persistence through split / merge / reload,
// limits, partial, write-back, determinism, config, cost benchmark).

#include "StarFluidGrid.hpp"
#include "StarJson.hpp"
#include "StarTime.hpp"
#include "StarRoot.hpp"
#include "StarAssets.hpp"
#include "StarFile.hpp"
#include "StarWorldServer.hpp"

#include "gtest/gtest.h"

#include <iostream>

using namespace Star;

namespace {

FluidGridConfig testConfig() {
  FluidGridConfig config;
  config.enabled = true;
  config.tierRates = {20.0, 80.0, 300.0};
  config.directRate = 300.0;
  config.pipeVolume = 1.0;
  return config;
}

FluidNodeRegistration pipe(int x, int y = 0, int tier = 1) {
  FluidNodeRegistration r;
  r.type = FluidNodeType::Pipe;
  r.objectName = "sb2_pipe";
  r.tier = tier;
  r.persist = false;
  r.spaces = {Vec2I(x, y)};
  return r;
}

// w x h tank with its lower left corner at (x, y)
FluidNodeRegistration tank(int x, int y, double capacity, String fluid = {}, double content = 0.0, int w = 2, int h = 2) {
  FluidNodeRegistration r;
  r.type = FluidNodeType::Tank;
  r.objectName = "sb2_tank";
  r.capacity = capacity;
  r.fluid = std::move(fluid);
  r.content = content;
  for (int i = 0; i < w; ++i) {
    for (int j = 0; j < h; ++j)
      r.spaces.append(Vec2I(x + i, y + j));
  }
  return r;
}

FluidNodeRegistration port(int x, int y = 0) {
  FluidNodeRegistration r;
  r.type = FluidNodeType::Port;
  r.objectName = "sb2_pump";
  r.spaces = {Vec2I(x, y)};
  return r;
}

double total(FluidGrid const& grid, List<EntityId> const& ids) {
  double sum = 0.0;
  for (auto id : ids) {
    if (auto c = grid.nodeContent(id))
      sum += c->second;
  }
  return sum;
}

}

TEST(FluidGridTest, ConfigDefaultsAndValidation) {
  auto defaults = FluidGridConfig::fromJson(Json());
  EXPECT_FALSE(defaults.enabled);
  EXPECT_EQ(defaults.tierRates.size(), 3u);
  EXPECT_EQ(defaults.tierRate(1), 20.0);
  EXPECT_EQ(defaults.tierRate(3), 300.0);
  EXPECT_EQ(defaults.tierRate(9), 300.0); // clamped to the last tier
  EXPECT_EQ(defaults.tierRate(0), 20.0);

  auto parsed = FluidGridConfig::fromJson(Json::parseJson(R"({"schema_version": 1, "enabled": true, "tier_rates": [5, 10], "max_networks_per_world": 3})"));
  EXPECT_TRUE(parsed.enabled);
  EXPECT_EQ(parsed.tierRate(2), 10.0);
  EXPECT_EQ(parsed.maxNetworksPerWorld, 3u);

  EXPECT_THROW(FluidGridConfig::fromJson(Json::parseJson(R"({"schema_version": 2})")), FluidGridException);
  EXPECT_THROW(FluidGridConfig::fromJson(Json::parseJson(R"({"tier_rates": []})")), FluidGridException);
  EXPECT_THROW(FluidGridConfig::fromJson(Json::parseJson(R"({"tier_rates": [10, -1]})")), FluidGridException);
  EXPECT_THROW(FluidGridConfig::fromJson(Json::parseJson(R"({"max_pipes_per_network": 0})")), FluidGridException);
  EXPECT_THROW(FluidGridConfig::fromJson(Json::parseJson(R"([1, 2])")), FluidGridException);
}

TEST(FluidGridTest, AdjacencyBuildsNetworks) {
  FluidGrid grid(testConfig());
  // pump(0) - pipe(1) - pipe(2) - tank(3..4, 0..1) ; pipe(10) alone ;
  // diagonal pipe (5,2) touches the tank only at a corner: not connected
  grid.addNode(1, port(0));
  grid.addNode(2, pipe(1));
  grid.addNode(3, pipe(2));
  grid.addNode(4, tank(3, 0, 100));
  grid.addNode(5, pipe(10));
  grid.addNode(6, pipe(5, 2));
  EXPECT_TRUE(grid.nodeState(2) == FluidNodeState::Pending);
  grid.update(0.5);

  EXPECT_EQ(grid.networkCount(), 3u);
  auto info = grid.networkInfo(1);
  EXPECT_EQ(info.get("network"), grid.networkInfo(4).get("network"));
  EXPECT_EQ(info.getInt("pipes"), 2);
  EXPECT_EQ(info.getInt("tanks"), 1);
  EXPECT_EQ(info.getInt("ports"), 1);
  EXPECT_DOUBLE_EQ(info.getDouble("volume"), 102.0); // tank + 2 pipe segments
  EXPECT_EQ(info.getString("state"), "empty");
  EXPECT_EQ(info.get("network").getInt(0), 0); // id = smallest tile
  EXPECT_NE(grid.networkInfo(5).get("network"), info.get("network"));
  EXPECT_NE(grid.networkInfo(6).get("network"), info.get("network"));
  EXPECT_EQ(grid.nodeAt(Vec2I(4, 1)), EntityId(4));

  // No change: no rebuild
  size_t rebuilds = grid.rebuilds();
  grid.update(0.5);
  grid.update(0.5);
  EXPECT_EQ(grid.rebuilds(), rebuilds);

  // A pipe at (5,1) joins the lone diagonal pipe to the tank network
  grid.addNode(7, pipe(5, 1));
  grid.update(0.5);
  EXPECT_EQ(grid.rebuilds(), rebuilds + 1);
  EXPECT_EQ(grid.networkInfo(6).get("network"), info.get("network"));

  // Closing a valve (non conductive pipe) splits the line
  grid.setConductive(3, false);
  grid.update(0.5);
  EXPECT_TRUE(grid.nodeState(3) == FluidNodeState::Isolated);
  EXPECT_NE(grid.networkInfo(1).get("network"), grid.networkInfo(4).get("network"));
  EXPECT_EQ(grid.networkInfo(3).getString("state"), "isolated");
}

TEST(FluidGridTest, WrapsAroundTheWorld) {
  FluidGrid grid(testConfig());
  grid.setWrapWidth(100);
  grid.addNode(1, pipe(99));
  grid.addNode(2, pipe(100)); // registered as x = 0
  grid.addNode(3, pipe(-2));  // registered as x = 98
  grid.update(0.5);
  EXPECT_EQ(grid.networkCount(), 1u);
  EXPECT_EQ(grid.networkInfo(1).get("network"), grid.networkInfo(2).get("network"));
  EXPECT_EQ(grid.networkInfo(3).get("network"), grid.networkInfo(2).get("network"));
  EXPECT_EQ(grid.nodeAt(Vec2I(0, 0)), EntityId(2));
  EXPECT_EQ(grid.nodeAt(Vec2I(198, 0)), EntityId(3));
}

TEST(FluidGridTest, PushPullPressureAndThroughput) {
  FluidGrid grid(testConfig());
  grid.addNode(1, port(0));
  grid.addNode(2, pipe(1, 0, 2)); // tier 2: 80/s
  grid.addNode(3, pipe(2, 0, 1)); // tier 1: 20/s, the weakest decides
  grid.addNode(4, tank(3, 0, 98));
  grid.addNode(5, port(5));
  grid.update(1.0);

  auto info = grid.networkInfo(1);
  EXPECT_DOUBLE_EQ(info.getDouble("rate"), 20.0);
  EXPECT_EQ(info.getInt("tier"), 1);

  // Budget for an interval of 1 s: 20 units in and 20 out
  EXPECT_DOUBLE_EQ(grid.push(1, "water", 15.0), 15.0);
  EXPECT_DOUBLE_EQ(grid.push(1, "water", 15.0), 5.0);
  EXPECT_DOUBLE_EQ(grid.push(1, "water", 1.0), 0.0);
  EXPECT_EQ(grid.lastRefusal(1).getString("reason"), "throughput");
  EXPECT_EQ(grid.pushRefusal(1, "water"), String("throughput"));

  grid.update(1.0);
  info = grid.networkInfo(5);
  EXPECT_EQ(info.getString("fluid"), "water");
  EXPECT_DOUBLE_EQ(info.getDouble("content"), 20.0);
  EXPECT_DOUBLE_EQ(info.getDouble("pressure"), 0.2);
  EXPECT_DOUBLE_EQ(info.getDouble("inRate"), 20.0);
  EXPECT_EQ(info.getString("state"), "ok");
  // Tank share = content * 98 / 100
  EXPECT_NEAR(grid.nodeContent(4)->second, 19.6, 1e-9);
  EXPECT_EQ(grid.nodeContent(4)->first, "water");
  EXPECT_EQ(grid.nodeContent(5)->second, 0.0); // ports hold nothing

  // Second fluid refused with a readable reason
  EXPECT_DOUBLE_EQ(grid.push(1, "methane", 5.0), 0.0);
  auto refusal = grid.lastRefusal(1);
  EXPECT_EQ(refusal.getString("reason"), "fluid_mismatch");
  EXPECT_EQ(refusal.getString("fluid"), "methane");
  EXPECT_EQ(refusal.getString("networkFluid"), "water");

  // Pull with a filter, pull without
  EXPECT_DOUBLE_EQ(grid.pull(5, 3.0, String("lava")).second, 0.0);
  EXPECT_EQ(grid.lastRefusal(5).getString("reason"), "fluid_mismatch");
  auto taken = grid.pull(5, 3.0, String("water"));
  EXPECT_EQ(taken.first, "water");
  EXPECT_DOUBLE_EQ(taken.second, 3.0);
  EXPECT_TRUE(grid.lastRefusal(5).isNull());
  EXPECT_DOUBLE_EQ(grid.pull(5, 100.0).second, 17.0); // out budget 20 - 3
  EXPECT_DOUBLE_EQ(grid.pull(5, 1.0).second, 0.0);
  EXPECT_EQ(grid.lastRefusal(5).getString("reason"), "empty");

  // Emptied: the fluid is released, another one may come in
  grid.update(1.0);
  EXPECT_TRUE(grid.networkInfo(1).get("fluid").isNull());
  EXPECT_DOUBLE_EQ(grid.push(1, "methane", 5.0), 5.0);
}

TEST(FluidGridTest, FullAndNoStorage) {
  FluidGrid grid(testConfig());
  grid.addNode(1, port(0));
  grid.addNode(2, tank(1, 0, 10));
  grid.addNode(3, port(10));
  grid.addNode(4, port(11)); // two ports, no volume
  grid.update(1.0);
  EXPECT_EQ(grid.networkInfo(1).getDouble("rate"), 300.0); // no pipe: direct rate
  EXPECT_DOUBLE_EQ(grid.push(1, "water", 50.0), 10.0);
  EXPECT_EQ(grid.pushRefusal(1, "water"), String("full"));
  grid.update(1.0);
  EXPECT_EQ(grid.networkInfo(2).getString("state"), "full");
  EXPECT_DOUBLE_EQ(grid.networkInfo(2).getDouble("pressure"), 1.0);

  EXPECT_DOUBLE_EQ(grid.push(3, "water", 1.0), 0.0);
  EXPECT_EQ(grid.lastRefusal(3).getString("reason"), "no_storage");
}

TEST(FluidGridTest, NotConnectedReasons) {
  FluidGrid grid(testConfig());
  grid.addNode(1, port(0));
  EXPECT_DOUBLE_EQ(grid.push(1, "water", 1.0), 0.0);
  EXPECT_EQ(grid.lastRefusal(1).getString("reason"), "pending");
  EXPECT_EQ(grid.pushRefusal(99, "water"), String("not_registered"));
  grid.setConductive(1, false);
  grid.update(0.5);
  EXPECT_EQ(grid.pushRefusal(1, "water"), String("isolated"));
  EXPECT_EQ(grid.pushRefusal(1, ""), String("isolated"));
}

TEST(FluidGridTest, OneFluidPerNetworkBlocksTheJoin) {
  FluidGrid grid(testConfig());
  // water tank (0..1) and methane tank (3..4), pipe placed at x = 2 between
  grid.addNode(1, tank(0, 0, 50, "water", 30));
  grid.addNode(2, tank(3, 0, 50, "methane", 10));
  grid.update(0.5);
  EXPECT_EQ(grid.networkCount(), 2u);

  grid.addNode(3, pipe(2));
  grid.update(0.5);
  // The pipe joins the first network in position order (water), the
  // methane tank stays out and both sides say why.
  EXPECT_EQ(grid.networkCount(), 2u);
  auto water = grid.networkInfo(1);
  EXPECT_EQ(water.get("network"), grid.networkInfo(3).get("network"));
  EXPECT_NE(water.get("network"), grid.networkInfo(2).get("network"));
  ASSERT_EQ(water.getArray("conflicts").size(), 1u);
  EXPECT_EQ(water.getArray("conflicts")[0].getString("other"), "methane");
  auto methaneNode = grid.networkInfo(2).get("node");
  EXPECT_EQ(methaneNode.get("conflict").getString("fluid"), "methane");
  EXPECT_EQ(methaneNode.get("conflict").getString("other"), "water");
  EXPECT_NEAR(total(grid, {1, 2, 3}), 40.0, 1e-9);

  // Drain the methane tank completely: next update releases its fluid and
  // the rebuild joins it to the water network.
  grid.addNode(4, port(5));
  grid.update(0.5);
  EXPECT_DOUBLE_EQ(grid.pull(4, 100.0).second, 10.0);
  grid.update(0.5); // empty -> dirty
  grid.update(0.5); // rebuild
  EXPECT_EQ(grid.networkCount(), 1u);
  EXPECT_EQ(grid.networkInfo(2).getString("fluid"), "water");
  EXPECT_NEAR(total(grid, {1, 2, 3, 4}), 30.0, 1e-9);
  // Equal pressure: 30 over 101 volume
  EXPECT_NEAR(grid.nodeContent(2)->second, 30.0 * 50.0 / 101.0, 1e-9);
}

TEST(FluidGridTest, ContentSurvivesSplitMergeAndReload) {
  FluidGrid grid(testConfig());
  // tank A (0..1) - pipes 2..5 - tank B (6..7)
  grid.addNode(1, tank(0, 0, 100, "water", 80));
  for (int x = 2; x <= 5; ++x)
    grid.addNode(10 + x, pipe(x));
  grid.addNode(2, tank(6, 0, 100));
  grid.update(0.5);
  ASSERT_EQ(grid.networkCount(), 1u);
  List<EntityId> all = {1, 2, 12, 13, 14, 15};
  EXPECT_NEAR(total(grid, all), 80.0, 1e-9);
  // Pressure equal: both tanks hold the same
  EXPECT_NEAR(grid.nodeContent(1)->second, grid.nodeContent(2)->second, 1e-9);

  // Break a middle pipe: its share is gone, the rest splits and keeps its
  // content where it was.
  auto broken = grid.removeNode(13);
  ASSERT_TRUE(broken.isValid());
  EXPECT_EQ(broken->first, "water");
  EXPECT_NEAR(broken->second, 80.0 / 204.0, 1e-9);
  grid.update(0.5);
  EXPECT_EQ(grid.networkCount(), 2u);
  EXPECT_NEAR(total(grid, {1, 2, 12, 14, 15}), 80.0 - broken->second, 1e-9);

  // Unload tank B (uninit) and reload it from its saved share
  auto saved = grid.removeNode(2);
  ASSERT_TRUE(saved.isValid());
  grid.update(0.5);
  grid.addNode(2, tank(6, 0, 100, saved->first, saved->second));
  grid.update(0.5);
  EXPECT_NEAR(grid.nodeContent(2)->second + grid.nodeContent(14)->second + grid.nodeContent(15)->second,
      saved->second + 2.0 * 80.0 / 204.0, 1e-9);

  // Repair the pipe: merge, total kept
  double before = total(grid, {1, 2, 12, 14, 15});
  grid.addNode(13, pipe(3));
  grid.update(0.5);
  EXPECT_EQ(grid.networkCount(), 1u);
  EXPECT_NEAR(total(grid, all), before, 1e-9);

  // Restored content above the capacity is clamped, never invented
  grid.addNode(3, tank(20, 0, 10, "water", 50));
  EXPECT_DOUBLE_EQ(grid.nodeContent(3)->second, 10.0);
}

TEST(FluidGridTest, ReRegistrationKeepsContent) {
  FluidGrid grid(testConfig());
  grid.addNode(1, tank(0, 0, 100, "oil", 40));
  grid.addNode(2, port(2));
  grid.update(0.5);
  // The script re-registers (e.g. after the scriptless parameter): content kept
  grid.addNode(1, tank(0, 0, 100, "", 0));
  grid.update(0.5);
  EXPECT_DOUBLE_EQ(grid.nodeContent(1)->second, 40.0);
  EXPECT_EQ(grid.nodeContent(1)->first, "oil");
  // Smaller capacity on re-registration clamps
  grid.addNode(1, tank(0, 0, 25));
  EXPECT_DOUBLE_EQ(grid.nodeContent(1)->second, 25.0);
}

TEST(FluidGridTest, Limits) {
  auto config = testConfig();
  config.maxPipesPerNetwork = 3;
  config.maxNetworksPerWorld = 2;
  FluidGrid grid(config);
  for (int x = 0; x < 5; ++x)
    grid.addNode(1 + x, pipe(x));
  grid.update(0.5);
  EXPECT_EQ(grid.networkInfo(1).getInt("pipes"), 3);
  EXPECT_TRUE(grid.nodeState(4) == FluidNodeState::OverLimit);
  EXPECT_EQ(grid.networkInfo(4).get("node").getString("limit"), "pipes_per_network");
  // Pipe 5 sits behind the over limit pipe: its own network
  EXPECT_TRUE(grid.nodeState(5) == FluidNodeState::Connected);
  EXPECT_EQ(grid.networkCount(), 2u);

  // A third network is over the world limit
  grid.addNode(10, pipe(50));
  grid.update(0.5);
  EXPECT_TRUE(grid.nodeState(10) == FluidNodeState::OverLimit);
  EXPECT_EQ(grid.networkInfo(10).get("node").getString("limit"), "networks_per_world");
  EXPECT_EQ(grid.pushRefusal(10, "water"), String("over_limit"));
  EXPECT_EQ(grid.stats().getInt("overLimit"), 2);
}

TEST(FluidGridTest, PartialNetwork) {
  FluidGrid grid(testConfig());
  bool loaded = false;
  grid.setLoadedCheck([&](Vec2I const& tile) { return tile[0] < 3 || loaded; });
  grid.addNode(1, pipe(1));
  grid.addNode(2, pipe(2)); // its right neighbour (3) is not loaded
  grid.update(0.5);
  EXPECT_TRUE(grid.networkInfo(1).getBool("partial"));
  EXPECT_EQ(grid.networkInfo(1).getString("state"), "partial");
  loaded = true;
  grid.update(0.5);
  EXPECT_FALSE(grid.networkInfo(1).getBool("partial"));
}

TEST(FluidGridTest, WriteBackOnlyOnChange) {
  FluidGrid grid(testConfig());
  grid.addNode(1, port(0));
  grid.addNode(2, tank(1, 0, 100));
  grid.addNode(3, pipe(3)); // pipes do not persist while running
  grid.update(1.0);
  grid.takeSyncs();

  // The first fluid in an empty tank is always written (fluid changed)
  grid.push(1, "water", 0.5);
  grid.update(1.0);
  EXPECT_EQ(grid.takeSyncs().size(), 1u);
  // Below 1 % of the tank: not written
  grid.push(1, "water", 0.5);
  grid.update(1.0);
  EXPECT_TRUE(grid.takeSyncs().empty());
  grid.push(1, "water", 10.0);
  grid.update(1.0);
  auto syncs = grid.takeSyncs();
  ASSERT_EQ(syncs.size(), 1u);
  EXPECT_EQ(syncs[0].entityId, 2);
  EXPECT_EQ(syncs[0].fluid, "water");
  EXPECT_NEAR(syncs[0].content, 11.0 * 100.0 / 101.0, 1e-9);
  grid.update(1.0);
  EXPECT_TRUE(grid.takeSyncs().empty());
}

TEST(FluidGridTest, Determinism) {
  auto run = [](bool reverse) {
    FluidGrid grid(testConfig());
    List<pair<EntityId, FluidNodeRegistration>> nodes;
    nodes.append({1, tank(0, 0, 50, "water", 20)});
    nodes.append({2, pipe(2)});
    nodes.append({3, tank(3, 0, 50, "lava", 20)});
    nodes.append({4, pipe(5)});
    nodes.append({5, tank(6, 0, 50)});
    if (reverse)
      nodes.reverse();
    for (auto const& p : nodes)
      grid.addNode(p.first, p.second);
    grid.update(0.5);
    return grid.networks();
  };
  EXPECT_EQ(run(false), run(true));
}

TEST(FluidGridTest, UpdateCost) {
  // Cost of the fluid step for one base of N nodes: 70% pipes (tier mix),
  // 10% tanks, 20% ports, laid out as 10 parallel pipelines, plus one
  // push / pull per port per step (scripts every 0.5 s).
  for (int n : {50, 200, 1000}) {
    FluidGrid grid(testConfig());
    List<EntityId> ports;
    int lines = 10;
    int perLine = n / lines;
    EntityId id = 1;
    for (int line = 0; line < lines; ++line) {
      int y = line * 4;
      int x = 0;
      for (int i = 0; i < perLine; ++i) {
        int kind = i % 10;
        if (kind == 0 || kind == 9) {
          grid.addNode(id, port(x, y));
          ports.append(id);
          x += 1;
        } else if (kind == 5) {
          grid.addNode(id, tank(x, y, 200, {}, 0, 2, 2));
          x += 2;
        } else {
          grid.addNode(id, pipe(x, y, 1 + (i % 3)));
          x += 1;
        }
        ++id;
      }
    }
    grid.update(0.5);

    auto step = [&](int k) {
      for (size_t i = 0; i < ports.size(); ++i) {
        if (i % 2 == 0)
          grid.push(ports[i], "water", 5.0);
        else
          grid.pull(ports[i], 3.0);
      }
      grid.update(0.5);
      grid.takeSyncs();
      (void)k;
    };

    int const rounds = 200;
    auto start = Time::monotonicMicroseconds();
    for (int k = 0; k < rounds; ++k)
      step(k);
    double steady = double(Time::monotonicMicroseconds() - start) / rounds;

    start = Time::monotonicMicroseconds();
    for (int k = 0; k < rounds; ++k) {
      grid.setConductive(2, k % 2 == 0); // forces a rebuild every step
      step(k);
    }
    double rebuild = double(Time::monotonicMicroseconds() - start) / rounds;

    std::cout << "[ sb2 F19 ] " << n << " nodes, " << grid.networkCount() << " networks: steady step " << steady
              << " us, step with graph rebuild " << rebuild << " us (incl. " << ports.size() << " port push/pull calls)" << std::endl;
    EXPECT_LT(steady, 20000.0);
    EXPECT_LT(rebuild, 50000.0);
  }
}

TEST(FluidGridTest, ForkAssetsKeepFluidsOff) {
  // The fork ships the fluid networks switched off: nothing changes until
  // the sb2 mod enables them.
  auto assets = Root::singleton().assets();
  auto config = FluidGridConfig::fromJson(assets->json("/configs/sb2_fluid.config"));
  EXPECT_FALSE(config.enabled);
  EXPECT_EQ(config.tierRate(2), 80.0);
  for (auto level : {"minimum", "low", "medium", "high"}) {
    auto timing = assets->json("/worldserver.config").query(strf("fidelitySettings.{}.fluidUpdate", level));
    EXPECT_EQ(timing.getInt(0), 30);
  }

  WorldServer world(Vec2U(256, 256), File::ephemeralFile());
  ASSERT_TRUE((bool)world.fluidGrid());
  EXPECT_FALSE(world.fluidGrid()->enabled());
  for (int i = 0; i < 70; ++i)
    world.update(1.0f / 60.0f);
  EXPECT_EQ(world.fluidGrid()->rebuilds(), 0u);
}
