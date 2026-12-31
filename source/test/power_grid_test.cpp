// sb2: F17 native power grid tests (graph, balance, priorities, hysteresis,
// batteries, determinism, fuel counter, config, cost benchmark).

#include "StarPowerGrid.hpp"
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

PowerGridConfig testConfig() {
  PowerGridConfig config;
  config.enabled = true;
  config.batchMargin = 0.0;
  config.restoreMargin = 0.10;
  config.restoreDelay = 3.0;
  config.demandWindow = 5.0;
  config.partialGrace = 10.0;
  config.classByObject["lifesupport"] = "life";
  config.classByObject["radio"] = "comfort";
  config.classByObject["tray"] = "farming";
  return config;
}

PowerNodeRegistration reg(PowerNodeType type, String name = "machine", double requiredPower = 0.0) {
  PowerNodeRegistration r;
  r.type = type;
  r.objectName = std::move(name);
  r.requiredPower = requiredPower;
  return r;
}

PowerNodeRegistration battery(double capacity, double stored) {
  PowerNodeRegistration r = reg(PowerNodeType::Battery, "battery");
  r.capacity = capacity;
  r.stored = stored;
  return r;
}

PowerNodeTopology topo(EntityId id, int x, List<int> links = {}, bool missing = false) {
  PowerNodeTopology t;
  t.entityId = id;
  t.position = Vec2I(x, 0);
  for (int l : links)
    t.links.append(Vec2I(l, 0));
  t.missingNeighbor = missing;
  return t;
}

// Runs one "second": solve, then every consumer in `requests` asks for its
// joules.  Returns which requests succeeded.
struct Driver {
  PowerGrid& grid;
  double t = 0.0;

  Map<EntityId, bool> second(Map<EntityId, double> const& requests) {
    t += 1.0;
    grid.solve(t, 1.0);
    Map<EntityId, bool> result;
    for (auto const& p : requests)
      result[p.first] = grid.request(p.first, p.second);
    return result;
  }
};

}

TEST(PowerGridTest, ConfigDefaultsAndValidation) {
  auto defaults = PowerGridConfig::fromJson(Json());
  EXPECT_FALSE(defaults.enabled);
  EXPECT_EQ(defaults.classes.size(), 5u);
  EXPECT_EQ(defaults.classes.first(), "life");

  auto parsed = PowerGridConfig::fromJson(Json::parseJson(R"({"schema_version": 1, "enabled": true, "class_by_object": {"x": "comfort"}})"));
  EXPECT_TRUE(parsed.enabled);
  EXPECT_EQ(parsed.classByObject.get("x"), "comfort");

  EXPECT_THROW(PowerGridConfig::fromJson(Json::parseJson(R"({"schema_version": 2})")), PowerGridException);
  EXPECT_THROW(PowerGridConfig::fromJson(Json::parseJson(R"({"class_by_object": {"x": "nope"}})")), PowerGridException);
  EXPECT_THROW(PowerGridConfig::fromJson(Json::parseJson(R"({"default_class": "nope"})")), PowerGridException);
}

TEST(PowerGridTest, GraphFromWires) {
  PowerGrid grid(testConfig());
  // 1 gen -- 2 relay -- 3 consumer ; 4 consumer wired to 3 ; 5 consumer alone
  grid.addNode(1, reg(PowerNodeType::Output, "gen"));
  grid.addNode(2, reg(PowerNodeType::Relay, "conduit"));
  grid.addNode(3, reg(PowerNodeType::Input));
  grid.addNode(4, reg(PowerNodeType::Input));
  grid.addNode(5, reg(PowerNodeType::Input));
  // 6 is wired to a non power object at x=50 (ignored, not partial)
  grid.addNode(6, reg(PowerNodeType::Input));
  grid.setTopology({topo(1, 1, {2}), topo(2, 2, {3}), topo(3, 3), topo(4, 4, {3}), topo(5, 5), topo(6, 6, {50})});
  grid.solve(1.0, 1.0);

  EXPECT_EQ(grid.networkCount(), 3u);
  auto net1 = grid.networkInfo(1);
  EXPECT_EQ(net1.get("network"), grid.networkInfo(4).get("network"));
  EXPECT_NE(net1.get("network"), grid.networkInfo(5).get("network"));
  EXPECT_EQ(net1.get("network").getInt(0), 1); // id = smallest position
  EXPECT_EQ(grid.networkInfo(6).getString("state"), "ok");

  // Switching the relay off splits the network (FU conduit storage.on)
  grid.setConductive(2, false);
  grid.solve(2.0, 1.0);
  EXPECT_NE(grid.networkInfo(1).get("network"), grid.networkInfo(3).get("network"));
  EXPECT_EQ(grid.networkInfo(3).get("network"), grid.networkInfo(4).get("network"));

  // Unchanged topology does not rebuild
  size_t rebuilds = grid.topologyRebuilds();
  grid.setTopology({topo(1, 1, {2}), topo(2, 2, {3}), topo(3, 3), topo(4, 4, {3}), topo(5, 5), topo(6, 6, {50})});
  grid.solve(3.0, 1.0);
  EXPECT_EQ(grid.topologyRebuilds(), rebuilds);

  // Removing the generator removes it from its network
  grid.removeNode(1);
  grid.solve(4.0, 1.0);
  EXPECT_FALSE(grid.hasNode(1));
  EXPECT_TRUE(grid.networkInfo(1).isNull());
}

TEST(PowerGridTest, BatteriesAreLeavesAndMayBeShared) {
  PowerGrid grid(testConfig());
  // 1 gen -- 10 battery -- 2 consumer : the battery does not join 1 and 2,
  // but feeds both networks (FU fupower.lua returns early for batteries).
  grid.addNode(1, reg(PowerNodeType::Output, "gen"));
  grid.addNode(2, reg(PowerNodeType::Input));
  grid.addNode(10, battery(1000, 500));
  grid.setTopology({topo(1, 1, {10}), topo(10, 10, {2}), topo(2, 2)});
  grid.solve(1.0, 1.0);
  EXPECT_NE(grid.networkInfo(1).get("network"), grid.networkInfo(2).get("network"));
  EXPECT_EQ(grid.networkInfo(1).getArray("batteries").size(), 1u);
  EXPECT_EQ(grid.networkInfo(2).getArray("batteries").size(), 1u);

  // A battery alone is its own network
  grid.addNode(11, battery(100, 0));
  grid.setTopology({topo(11, 20)});
  grid.solve(2.0, 1.0);
  EXPECT_EQ(grid.networkInfo(11).getArray("batteries").size(), 1u);
}

TEST(PowerGridTest, BalanceAndPool) {
  PowerGrid grid(testConfig());
  Driver d{grid};
  grid.addNode(1, reg(PowerNodeType::Output, "gen"), 0.5);
  grid.addNode(2, reg(PowerNodeType::Input, "a", 40), 0.5);
  grid.addNode(3, reg(PowerNodeType::Input, "b", 40), 0.5);
  grid.addNode(4, reg(PowerNodeType::Input, "idle", 0), 0.5);
  grid.setTopology({topo(1, 1, {2, 3, 4}), topo(2, 2), topo(3, 3), topo(4, 4)});
  grid.setSupply(1, 100);

  auto r = d.second({{2, 40}, {3, 40}});
  EXPECT_TRUE(r[2]);
  EXPECT_TRUE(r[3]);
  auto info = grid.networkInfo(1);
  EXPECT_EQ(info.getString("state"), "ok");
  EXPECT_DOUBLE_EQ(info.getDouble("supply"), 100.0);

  // The idle consumer has no reservation but draws from the spare pool,
  // exactly like an FU machine that starts working.
  EXPECT_DOUBLE_EQ(grid.energy(4, false), 20.0);
  EXPECT_TRUE(grid.request(4, 15));
  EXPECT_FALSE(grid.request(4, 15)); // pool exhausted
  // A consumer may exceed its own budget out of the pool only (5 J left)
  EXPECT_TRUE(grid.request(2, 1));
  EXPECT_FALSE(grid.request(2, 10));
  EXPECT_TRUE(grid.request(2, 0)); // FU: amount <= 0 is always true

  // Unregistered entity: nothing (FU without entitylist)
  EXPECT_FALSE(grid.request(99, 1));
  EXPECT_DOUBLE_EQ(grid.energy(99, false), 0.0);
}

TEST(PowerGridTest, PrioritiesWholeOrNothing) {
  PowerGrid grid(testConfig());
  Driver d{grid};
  grid.addNode(1, reg(PowerNodeType::Output, "gen"), 0.5);
  grid.addNode(2, reg(PowerNodeType::Input, "radio", 15), 0.5);       // comfort
  grid.addNode(3, reg(PowerNodeType::Input, "smelter", 80), 0.5);     // production
  grid.addNode(4, reg(PowerNodeType::Input, "centrifuge", 30), 0.5);  // production
  grid.addNode(5, reg(PowerNodeType::Input, "lifesupport", 60), 0.5); // life
  grid.setTopology({topo(1, 1, {2, 3, 4, 5}), topo(2, 2), topo(3, 3), topo(4, 4), topo(5, 5)});
  grid.setSupply(1, 200);
  Map<EntityId, double> want{{2, 15}, {3, 80}, {4, 30}, {5, 60}};
  for (int i = 0; i < 3; ++i)
    d.second(want);
  EXPECT_EQ(grid.networkInfo(1).getString("state"), "ok");

  // 120 W: life 60 first, then production smelter 80 does not fit (60
  // left) -> shed, centrifuge 30 fits, comfort radio 15 fits.
  grid.setSupply(1, 120);
  auto r = d.second(want);
  EXPECT_TRUE(r[5]);
  EXPECT_FALSE(r[3]);
  EXPECT_TRUE(r[4]);
  EXPECT_TRUE(r[2]);
  auto info = grid.networkInfo(1);
  EXPECT_EQ(info.getString("state"), "brownout");
  EXPECT_FALSE(grid.isPowered(3));
  EXPECT_DOUBLE_EQ(grid.energy(3, false), 0.0);

  // "What goes first" list: comfort first, life last
  auto consumers = info.getArray("consumers");
  EXPECT_EQ(consumers.first().getString("object"), "radio");
  EXPECT_EQ(consumers.last().getString("object"), "lifesupport");

  // 50 W: life (60) cannot be powered at all, comfort radio still fits
  grid.setSupply(1, 50);
  r = d.second(want);
  EXPECT_FALSE(r[5]);
  EXPECT_TRUE(r[4]);
  EXPECT_TRUE(r[2]);

  // Manual class change moves the radio before production
  EXPECT_TRUE(grid.setClass(2, "life", 0));
  EXPECT_FALSE(grid.setClass(2, "nope", 0));
  EXPECT_EQ(grid.nodeClass(2)->first, "life");

  // Nothing generated, no battery: blackout
  grid.setSupply(1, 0);
  d.second(want);
  EXPECT_EQ(grid.networkInfo(1).getString("state"), "blackout");
}

TEST(PowerGridTest, HysteresisAndStagedRestore) {
  PowerGrid grid(testConfig());
  Driver d{grid};
  grid.addNode(1, reg(PowerNodeType::Output, "gen"), 0.5);
  grid.addNode(2, reg(PowerNodeType::Input, "lifesupport", 60), 0.5);
  grid.addNode(3, reg(PowerNodeType::Input, "tray", 20), 0.5);  // farming
  grid.addNode(4, reg(PowerNodeType::Input, "radio", 10), 0.5); // comfort
  grid.setTopology({topo(1, 1, {2, 3, 4}), topo(2, 2), topo(3, 3), topo(4, 4)});
  Map<EntityId, double> want{{2, 60}, {3, 20}, {4, 10}};
  grid.setSupply(1, 100);
  d.second(want);
  d.second(want);
  EXPECT_TRUE(grid.isPowered(3) && grid.isPowered(4));

  // Drop to 65 W: farming and comfort shed at once
  grid.setSupply(1, 65);
  d.second(want);
  EXPECT_FALSE(grid.isPowered(3));
  EXPECT_FALSE(grid.isPowered(4));

  // Back to 100 W: nothing comes back for restoreDelay (3 s) ...
  grid.setSupply(1, 100);
  d.second(want); // eligible since t
  EXPECT_FALSE(grid.isPowered(3));
  d.second(want);
  d.second(want);
  EXPECT_FALSE(grid.isPowered(3));
  // ... then one class per solve: farming first, comfort next solve
  d.second(want);
  EXPECT_TRUE(grid.isPowered(3));
  EXPECT_FALSE(grid.isPowered(4));
  d.second(want);
  EXPECT_TRUE(grid.isPowered(4));
  EXPECT_EQ(grid.networkInfo(1).getString("state"), "ok");

  // Spare below the restore margin: the shed consumer stays off.  At
  // 90.5 W life 60 + farming 20 leave 10.5; comfort needs 10 * 1.1 = 11 to
  // come back, so it stays shed although 10 W would fit.
  grid.setSupply(1, 65);
  d.second(want);
  EXPECT_FALSE(grid.isPowered(4));
  grid.setSupply(1, 90.5);
  for (int i = 0; i < 6; ++i)
    d.second(want);
  EXPECT_FALSE(grid.isPowered(4));

  // Events record the state changes
  EXPECT_GE(grid.networkInfo(1).getArray("events").size(), 3u);
}

TEST(PowerGridTest, BatteryChargeDischargeAndSync) {
  PowerGrid grid(testConfig());
  Driver d{grid};
  grid.addNode(1, reg(PowerNodeType::Output, "gen"), 0.5);
  grid.addNode(2, reg(PowerNodeType::Input, "machine", 40), 0.5);
  grid.addNode(10, battery(100, 0), 0.5);
  grid.addNode(11, battery(1000, 0), 0.5);
  grid.setTopology({topo(1, 1, {2, 10, 11}), topo(2, 2), topo(10, 10), topo(11, 11)});
  grid.setSupply(1, 100);

  d.second({{2, 40}});
  d.second({{2, 40}}); // settles 100 - 40 = 60 J evenly: 30 + 30
  EXPECT_NEAR(*grid.batteryStored(10), 30.0, 1e-9);
  EXPECT_NEAR(*grid.batteryStored(11), 30.0, 1e-9);
  auto syncs = grid.takeBatterySyncs();
  EXPECT_EQ(syncs.size(), 2u);
  EXPECT_TRUE(grid.takeBatterySyncs().empty());

  // Unused allocation is not lost: a granted consumer that does not
  // consume lets the whole surplus into the batteries (small one fills up,
  // the rest overflows to the big one).
  for (int i = 0; i < 3; ++i)
    d.second({});
  EXPECT_NEAR(*grid.batteryStored(10), 100.0, 1e-9);
  EXPECT_NEAR(*grid.batteryStored(11), 220.0, 1e-9); // 60 + 60 + 100 + 100 in, 100 in the small one

  // No generation: the consumer runs on batteries, they drain
  // proportionally to their charge.
  grid.setSupply(1, 0);
  d.second({}); // settles the last 100 W interval
  double before = *grid.batteryStored(10) + *grid.batteryStored(11);
  auto r = d.second({{2, 40}});
  EXPECT_TRUE(r[2]);
  EXPECT_EQ(grid.networkInfo(1).getString("state"), "on_battery");
  EXPECT_GT(grid.networkInfo(1).getDouble("batteryRunwaySeconds"), 0.0);
  d.second({{2, 40}});
  double after = *grid.batteryStored(10) + *grid.batteryStored(11);
  EXPECT_NEAR(before - after, 40.0, 1e-9);

  // FU receivePower / remove / setStoredEnergy on the working copy
  grid.addBatteryEnergy(10, 5);
  grid.addBatteryEnergy(10, -1000);
  EXPECT_DOUBLE_EQ(*grid.batteryStored(10), 0.0);
  grid.setBatteryStored(10, 42);
  EXPECT_DOUBLE_EQ(*grid.batteryStored(10), 42.0);
  EXPECT_FALSE(grid.batteryStored(2));

  // Empty batteries and no generation: blackout
  grid.setBatteryStored(10, 0);
  grid.setBatteryStored(11, 0);
  d.second({{2, 40}});
  r = d.second({{2, 40}});
  EXPECT_FALSE(r[2]);
  EXPECT_EQ(grid.networkInfo(1).getString("state"), "blackout");
}

TEST(PowerGridTest, DemandLearningAndBatches) {
  PowerGrid grid(testConfig());
  Driver d{grid};
  grid.addNode(1, reg(PowerNodeType::Output, "gen"), 0.5);
  // isn_requiredPower 100 but the machine really uses a 50 J batch every
  // second second (25 W average).
  grid.addNode(2, reg(PowerNodeType::Input, "machine", 100), 0.5);
  grid.setTopology({topo(1, 1, {2}), topo(2, 2)});
  grid.setSupply(1, 60);
  d.second({});
  // First interval: demand seeded from isn_requiredPower
  EXPECT_DOUBLE_EQ(grid.networkInfo(1).getDouble("demand"), 100.0);
  for (int i = 0; i < 6; ++i) {
    auto r = d.second(i % 2 == 0 ? Map<EntityId, double>{{2, 50}} : Map<EntityId, double>{});
    if (i % 2 == 0)
      EXPECT_TRUE(r[2]);
  }
  double demand = grid.networkInfo(1).getDouble("demand");
  EXPECT_GT(demand, 15.0);
  EXPECT_LT(demand, 35.0);
  // The reservation covers the largest batch, so the batch never starves
  EXPECT_GE(grid.energy(2, false), 50.0);
}

TEST(PowerGridTest, PartialNetworkGrace) {
  PowerGrid grid(testConfig());
  Driver d{grid};
  grid.addNode(1, reg(PowerNodeType::Output, "gen"), 0.5);
  grid.addNode(2, reg(PowerNodeType::Input, "machine", 30), 0.5);
  grid.setTopology({topo(1, 1, {2}), topo(2, 2)});
  grid.setSupply(1, 100);
  d.second({{2, 30}});
  d.second({{2, 30}});
  // A wire into an unloaded sector: last allocation for partialGrace
  grid.setTopology({topo(1, 1, {2, 99}, true), topo(2, 2)});
  auto r = d.second({{2, 30}});
  EXPECT_TRUE(r[2]);
  EXPECT_EQ(grid.networkInfo(1).getString("state"), "partial");
  for (int i = 0; i < 10; ++i)
    d.second({{2, 30}});
  r = d.second({{2, 30}});
  EXPECT_FALSE(r[2]);
}

TEST(PowerGridTest, FuelCounter) {
  PowerGrid grid(testConfig());
  grid.addNode(1, reg(PowerNodeType::Output, "isn_thermalgenerator"));
  grid.addNode(2, reg(PowerNodeType::Input));
  grid.setTopology({topo(1, 1, {2}), topo(2, 2)});
  grid.solve(1.0, 1.0);
  grid.countFuel(1, "coalore", 3);
  grid.countFuel(1, "coalore", 2);
  grid.countFuel(2, "coalore", 7); // not a generator: ignored
  EXPECT_EQ(grid.networkInfo(1).getObject("fuel").get("coalore").toUInt(), 5u);
  auto fuel = grid.fuelConsumed(true);
  EXPECT_EQ(fuel.get("coalore"), 5u);
  EXPECT_TRUE(grid.fuelConsumed(false).empty());
}

// sb2: networkInfo extras: grid clock, long run draw / uptime, fuel rate.
TEST(PowerGridTest, InfoClockAveragesAndFuelRate) {
  PowerGrid grid(testConfig());
  Driver d{grid};
  grid.addNode(1, reg(PowerNodeType::Output, "gen"), 0.0);
  grid.addNode(2, reg(PowerNodeType::Input, "machine", 30), 0.0);
  grid.setTopology({topo(1, 1, {2}), topo(2, 2)});
  grid.setSupply(1, 100);

  // First solve: nothing settled yet.
  d.second({{2, 30}});
  auto info = grid.networkInfo(1);
  EXPECT_DOUBLE_EQ(info.getDouble("now"), 1.0);
  EXPECT_DOUBLE_EQ(grid.now(), 1.0);
  EXPECT_DOUBLE_EQ(grid.stats().getDouble("now"), 1.0);
  EXPECT_DOUBLE_EQ(info.getDouble("since"), 1.0);
  EXPECT_TRUE(info.get("averageDraw").isNull());
  EXPECT_TRUE(info.get("uptime").isNull());

  // 9 more seconds at 30 W, all ok.
  for (int i = 0; i < 9; ++i)
    d.second({{2, 30}});
  info = grid.networkInfo(1);
  EXPECT_DOUBLE_EQ(info.getDouble("now"), 10.0);
  EXPECT_NEAR(info.getDouble("averageDraw"), 30.0, 1e-9);
  EXPECT_DOUBLE_EQ(info.getDouble("uptime"), 1.0);
  EXPECT_DOUBLE_EQ(info.getDouble("trackedSeconds"), 9.0);

  // Generator off, no battery: the machine is shed (blackout) for 10 s.
  grid.setSupply(1, 0);
  for (int i = 0; i < 10; ++i)
    d.second({{2, 30}});
  info = grid.networkInfo(1);
  EXPECT_EQ(info.getString("state"), "blackout");
  // 10 s blackout out of 19 tracked; the first second after the cut still
  // ran on the ok allocation.
  EXPECT_NEAR(info.getDouble("uptime"), 10.0 / 19.0, 1e-9);
  EXPECT_NEAR(info.getDouble("averageDraw"), 30.0 * 10.0 / 19.0, 1e-9);

  // Event times use the same clock as now.
  auto events = info.getArray("events");
  ASSERT_FALSE(events.empty());
  EXPECT_LE(events.last().getDouble("time"), info.getDouble("now"));
  EXPECT_GE(events.last().getDouble("time"), 11.0);

  // Fuel rate: none before a minute of generator life, then count / time.
  grid.countFuel(1, "coalore", 6);
  EXPECT_TRUE(grid.networkInfo(1).getObject("fuelPerMinute").empty());
  for (int i = 0; i < 100; ++i)
    d.second({});
  info = grid.networkInfo(1);
  EXPECT_NEAR(info.getObject("fuelPerMinute").get("coalore").toDouble(), 6.0 * 60.0 / 120.0, 1e-9);
}

TEST(PowerGridTest, Determinism) {
  auto run = [](bool reversed) {
    PowerGrid grid(testConfig());
    List<EntityId> ids = {1, 2, 3, 4, 5, 6, 10, 11};
    if (reversed)
      reverse(ids);
    for (auto id : ids) {
      if (id == 1 || id == 6)
        grid.addNode(id, reg(PowerNodeType::Output, "gen"), 0.5);
      else if (id >= 10)
        grid.addNode(id, battery(500, 100), 0.5);
      else
        grid.addNode(id, reg(PowerNodeType::Input, id == 2 ? "radio" : "machine", 25), 0.5);
    }
    List<PowerNodeTopology> t = {topo(1, 1, {2, 3, 10}), topo(2, 2), topo(3, 3, {4}), topo(4, 4, {5, 11}),
                                 topo(5, 5), topo(6, 6, {5}), topo(10, 10), topo(11, 11)};
    if (reversed)
      reverse(t);
    grid.setTopology(t);
    grid.setSupply(1, 40);
    grid.setSupply(6, 15);
    Driver d{grid};
    JsonArray trace;
    for (int i = 0; i < 12; ++i) {
      if (i == 6)
        grid.setSupply(1, 0);
      d.second({{2, 25}, {3, 25}, {4, 25}, {5, 25}});
      trace.append(grid.networkInfo(1));
      trace.append(grid.networks());
    }
    return Json(trace).repr();
  };
  EXPECT_EQ(run(false), run(true));
}

TEST(PowerGridTest, SolveCost) {
  // Cost of the grid step (topology signature + settle + allocate) for one
  // base of N nodes: 10% generators, 10% batteries, 60% consumers, 20%
  // conduits, chained by wires like a real FU base.
  for (int n : {50, 200, 1000}) {
    PowerGrid grid(testConfig());
    List<PowerNodeTopology> t;
    for (int i = 0; i < n; ++i) {
      EntityId id = i + 1;
      PowerNodeRegistration r;
      if (i % 10 == 0)
        r = reg(PowerNodeType::Output, "gen");
      else if (i % 10 == 1)
        r = battery(1000, 500);
      else if (i % 10 < 4)
        r = reg(PowerNodeType::Relay, "conduit");
      else
        r = reg(PowerNodeType::Input, i % 3 == 0 ? "radio" : "machine", 10);
      grid.addNode(id, r, 0.5);
      if (r.type == PowerNodeType::Output)
        grid.setSupply(id, 50);
      // Chain of non battery nodes, each battery hangs off its predecessor
      List<int> links;
      if (i % 10 != 1) {
        if (i + 1 < n)
          links.append(i + 1);
        if ((i + 1) % 10 == 1 && i + 2 < n)
          links.append(i + 2);
      }
      t.append(topo(id, i, links));
    }
    Driver d{grid};
    Map<EntityId, double> want;
    for (int i = 0; i < n; ++i) {
      if (i % 10 >= 4)
        want[i + 1] = 10;
    }
    grid.setTopology(t);
    d.second(want);

    int const rounds = 200;
    auto start = Time::monotonicMicroseconds();
    for (int k = 0; k < rounds; ++k) {
      grid.setTopology(t);
      d.second(want);
    }
    double steady = double(Time::monotonicMicroseconds() - start) / rounds;

    start = Time::monotonicMicroseconds();
    for (int k = 0; k < rounds; ++k) {
      grid.setConductive(3, k % 2 == 0); // forces a rebuild every solve
      grid.setTopology(t);
      d.second(want);
    }
    double rebuild = double(Time::monotonicMicroseconds() - start) / rounds;

    std::cout << "[ sb2 F17 ] " << n << " nodes: steady solve " << steady << " us, solve with topology rebuild " << rebuild
              << " us (incl. " << want.size() << " consumer requests)" << std::endl;
    // Generous bound so a slow CI box does not fail; the real numbers go
    // into the PR.
    EXPECT_LT(steady, 20000.0);
    EXPECT_LT(rebuild, 50000.0);
  }
}

TEST(PowerGridTest, ForkAssetsKeepGridOff) {
  // The fork ships the grid switched off: vanilla/FU behaviour unchanged
  // until the sb2 mod enables it.
  auto assets = Root::singleton().assets();
  auto config = PowerGridConfig::fromJson(assets->json("/configs/sb2_grid.config"));
  EXPECT_FALSE(config.enabled);
  EXPECT_EQ(config.classByObject.get("isn_atmosregulatornew"), "life");
  for (auto level : {"minimum", "low", "medium", "high"}) {
    auto timing = assets->json("/worldserver.config").query(strf("fidelitySettings.{}.powerGridUpdate", level));
    EXPECT_EQ(timing.getInt(0), 60);
  }

  WorldServer world(Vec2U(256, 256), File::ephemeralFile());
  ASSERT_TRUE((bool)world.powerGrid());
  EXPECT_FALSE(world.powerGrid()->enabled());
  for (int i = 0; i < 130; ++i)
    world.update(1.0f / 60.0f);
  EXPECT_FALSE(world.registerPowerNode(12345, JsonObject{{"type", "output"}}));
}
