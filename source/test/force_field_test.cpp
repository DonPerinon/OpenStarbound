// sb2: F20 force field tests (geometry, team filter, capacitor, power grid
// interplay, replication, limits, cost benchmark).

#include "StarForceField.hpp"
#include "StarPowerGrid.hpp"
#include "StarJson.hpp"
#include "StarTime.hpp"
#include "StarRoot.hpp"
#include "StarAssets.hpp"
#include "StarFile.hpp"
#include "StarRandom.hpp"
#include "StarWorldServer.hpp"
#include "StarProjectile.hpp"
#include "StarProjectileDatabase.hpp"
#include "StarMonster.hpp"
#include "StarMonsterDatabase.hpp"

#include "gtest/gtest.h"

#include <iostream>

using namespace Star;

namespace {

double const Dt = 1.0 / 60.0;

FieldManagerConfig testConfig() {
  FieldManagerConfig c;
  c.enabled = true;
  c.capacity = 1000.0;
  c.rechargeWatts = 100.0;
  c.joulesPerDamage = 4.0;
  c.baseWatts = 20.0;
  c.wattsPerTile = 0.5;
  c.collapseCooldown = 10.0;
  c.restoreFraction = 0.5;
  c.powerGrace = 0.5;
  c.powerRestoreDelay = 3.0;
  c.minHitDamage = 1.0;
  c.hitOffset = 0.25f;
  c.hostilePushSpeed = 10.0f;
  c.replicateInterval = 0.25;
  return c;
}

FieldSettings circleField(Vec2F center, float radius, FieldPowerMode power = FieldPowerMode::Free) {
  FieldSettings s;
  s.shape = FieldShape::circle(center, radius);
  s.power = power;
  return s;
}

FieldSettings rectField(Vec2F center, Vec2F size, FieldPowerMode power = FieldPowerMode::Free) {
  FieldSettings s;
  s.shape = FieldShape::rect(center, size);
  s.power = power;
  return s;
}

EntityDamageTeam const Enemy(TeamType::Enemy);
EntityDamageTeam const Friendly(TeamType::Friendly);
EntityDamageTeam const Passive(TeamType::Passive);

void run(FieldManager& m, double seconds, double& now, FieldManager::PowerRequest const& request = {}) {
  int steps = (int)std::round(seconds / Dt);
  for (int i = 0; i < steps; ++i) {
    now += Dt;
    m.tickPower(Dt, now, request);
  }
}

}

TEST(ForceFieldTest, ConfigDefaultsAndValidation) {
  auto defaults = FieldManagerConfig::fromJson(Json());
  EXPECT_FALSE(defaults.enabled);
  EXPECT_EQ(defaults.maxFieldsPerWorld, 8u);
  EXPECT_THROW(FieldManagerConfig::fromJson(JsonObject{{"schema_version", 2}}), FieldException);
  EXPECT_THROW(FieldManagerConfig::fromJson(JsonObject{{"restore_fraction", 1.5}}), FieldException);
  EXPECT_THROW(FieldManagerConfig::fromJson(JsonObject{{"capacity", -1}}), FieldException);
  EXPECT_THROW(FieldManagerConfig::fromJson(JsonObject{{"capacity", "lots"}}), FieldException);

  // Settings from Lua: shape required, unknown enums rejected loudly
  EXPECT_THROW(FieldSettings::fromJson(JsonObject{}, Vec2F()), FieldException);
  EXPECT_THROW(FieldSettings::fromJson(JsonObject{{"shape", JsonObject{{"type", "hexagon"}, {"radius", 3}}}}, Vec2F()), FieldException);
  EXPECT_THROW(FieldSettings::fromJson(JsonObject{{"shape", JsonObject{{"type", "circle"}, {"radius", 0}}}}, Vec2F()), FieldException);
  EXPECT_THROW(FieldSettings::fromJson(JsonObject{{"shape", JsonObject{{"radius", 3}}}, {"projectilesIn", "some"}}, Vec2F()), FieldException);
  auto s = FieldSettings::fromJson(JsonObject{{"shape", JsonObject{{"type", "rect"}, {"size", JsonArray{10, 6}}, {"offset", JsonArray{1, 2}}}},
      {"team", "enemy"}, {"projectilesOut", "hostile"}, {"power", "script"}, {"capacity", 500}}, Vec2F(100, 50));
  EXPECT_EQ(s.shape.type, FieldShapeType::Rect);
  EXPECT_EQ(s.shape.center, Vec2F(101, 52));
  EXPECT_EQ(s.shape.halfSize, Vec2F(5, 3));
  EXPECT_EQ(s.team.type, TeamType::Enemy);
  EXPECT_EQ(s.projectilesIn, FieldProjectileFilter::Hostile);
  EXPECT_EQ(s.projectilesOut, FieldProjectileFilter::Hostile);
  EXPECT_EQ(s.power, FieldPowerMode::Script);
  EXPECT_DOUBLE_EQ(*s.capacity, 500.0);
}

TEST(ForceFieldTest, CircleGeometry) {
  auto c = FieldShape::circle(Vec2F(), 5.0f);
  EXPECT_TRUE(c.containsLocal(Vec2F(4.9f, 0)));
  EXPECT_FALSE(c.containsLocal(Vec2F(5.0f, 0)));
  EXPECT_TRUE(c.containsLocal(Vec2F(5.5f, 0), 1.0f));

  auto t = c.entryLocal(Vec2F(-10, 0), Vec2F(0, 0));
  ASSERT_TRUE(t.isValid());
  EXPECT_NEAR(*t, 0.5f, 1e-4f);
  // Tunneling: both ends outside, passes through
  t = c.entryLocal(Vec2F(-10, 1), Vec2F(10, 1));
  ASSERT_TRUE(t.isValid());
  // Tangent / miss / moving away
  EXPECT_FALSE(c.entryLocal(Vec2F(-10, 5), Vec2F(10, 5)).isValid());
  EXPECT_FALSE(c.entryLocal(Vec2F(-10, 6), Vec2F(10, 6)).isValid());
  EXPECT_FALSE(c.entryLocal(Vec2F(-6, 0), Vec2F(-10, 0)).isValid());
  // Starting inside is never an entry
  EXPECT_FALSE(c.entryLocal(Vec2F(0, 0), Vec2F(3, 0)).isValid());

  auto e = c.exitLocal(Vec2F(0, 0), Vec2F(10, 0));
  ASSERT_TRUE(e.isValid());
  EXPECT_NEAR(*e, 0.5f, 1e-4f);
  EXPECT_FALSE(c.exitLocal(Vec2F(0, 0), Vec2F(3, 0)).isValid());

  auto b = c.boundaryLocal(Vec2F(3, 0), 1.0f);
  EXPECT_NEAR(b.first[0], 6.0f, 1e-4f);
  EXPECT_NEAR(b.second[0], 1.0f, 1e-4f);
  EXPECT_NEAR(c.perimeter(), 2.0f * Constants::pi * 5.0f, 1e-3f);
}

TEST(ForceFieldTest, RectGeometry) {
  auto r = FieldShape::rect(Vec2F(), Vec2F(10, 4)); // half 5 x 2
  EXPECT_TRUE(r.containsLocal(Vec2F(4.9f, 1.9f)));
  EXPECT_FALSE(r.containsLocal(Vec2F(5.0f, 0)));

  auto t = r.entryLocal(Vec2F(-10, 0), Vec2F(0, 0));
  ASSERT_TRUE(t.isValid());
  EXPECT_NEAR(*t, 0.5f, 1e-4f);
  t = r.entryLocal(Vec2F(0, 10), Vec2F(0, -10)); // straight through, top edge
  ASSERT_TRUE(t.isValid());
  EXPECT_NEAR(*t, 0.4f, 1e-4f);
  EXPECT_FALSE(r.entryLocal(Vec2F(-10, 3), Vec2F(10, 3)).isValid()); // above
  EXPECT_FALSE(r.entryLocal(Vec2F(-10, 2), Vec2F(10, 2)).isValid()); // along the edge
  EXPECT_FALSE(r.entryLocal(Vec2F(4, 4), Vec2F(6, 2)).isValid());    // grazes the corner

  auto e = r.exitLocal(Vec2F(0, 0), Vec2F(0, 4));
  ASSERT_TRUE(e.isValid());
  EXPECT_NEAR(*e, 0.5f, 1e-4f);

  // Inside: pushed through the nearest side; outside: clamped onto the box
  auto b = r.boundaryLocal(Vec2F(4, 0.5f), 0.5f);
  EXPECT_EQ(b.first, Vec2F(5.5f, 0.5f));
  EXPECT_EQ(b.second, Vec2F(1, 0));
  b = r.boundaryLocal(Vec2F(0, -1.5f), 0.0f);
  EXPECT_EQ(b.first, Vec2F(0, -2));
  EXPECT_EQ(b.second, Vec2F(0, -1));
  EXPECT_FLOAT_EQ(r.perimeter(), 28.0f);
}

TEST(ForceFieldTest, TeamFilterAndDirections) {
  FieldManager m(testConfig(), WorldGeometry(1000, 1000));
  auto id = m.create(7, circleField(Vec2F(100, 100), 10)).id;
  ASSERT_NE(id, NullFieldId);

  // Hostile (enemy) projectile going in: stopped just outside the boundary
  auto hit = m.checkProjectile(Enemy, Vec2F(80, 100), Vec2F(95, 100));
  ASSERT_TRUE(hit.isValid());
  EXPECT_EQ(hit->field, id);
  EXPECT_EQ(hit->owner, 7);
  EXPECT_TRUE(hit->inward);
  EXPECT_NEAR(hit->point[0], 89.75f, 1e-3f);
  // Allied (friendly) projectile going in passes, and leaving passes too
  EXPECT_FALSE(m.checkProjectile(Friendly, Vec2F(80, 100), Vec2F(95, 100)).isValid());
  EXPECT_FALSE(m.checkProjectile(Friendly, Vec2F(100, 100), Vec2F(120, 100)).isValid());
  // Passive things never hurt anybody: pass
  EXPECT_FALSE(m.checkProjectile(Passive, Vec2F(80, 100), Vec2F(95, 100)).isValid());
  // Hostile projectile fired from inside going out passes by default
  EXPECT_FALSE(m.checkProjectile(Enemy, Vec2F(100, 100), Vec2F(120, 100)).isValid());
  // Moving inside / outside without crossing: nothing
  EXPECT_FALSE(m.checkProjectile(Enemy, Vec2F(98, 100), Vec2F(102, 100)).isValid());
  EXPECT_FALSE(m.checkProjectile(Enemy, Vec2F(50, 100), Vec2F(60, 100)).isValid());
  // Fast projectile tunneling through in one step
  EXPECT_TRUE(m.checkProjectile(Enemy, Vec2F(80, 101), Vec2F(130, 101)).isValid());

  // projectilesIn = all: allies are stopped too; projectilesOut = hostile
  auto s = *m.settings(id);
  s.projectilesIn = FieldProjectileFilter::All;
  s.projectilesOut = FieldProjectileFilter::Hostile;
  EXPECT_EQ(m.configure(id, s), "");
  EXPECT_TRUE(m.checkProjectile(Friendly, Vec2F(80, 100), Vec2F(95, 100)).isValid());
  auto out = m.checkProjectile(Enemy, Vec2F(100, 100), Vec2F(120, 100));
  ASSERT_TRUE(out.isValid());
  EXPECT_FALSE(out->inward);
  EXPECT_NEAR(out->point[0], 109.75f, 1e-3f); // stays inside
  EXPECT_FALSE(m.checkProjectile(Friendly, Vec2F(100, 100), Vec2F(120, 100)).isValid());

  // An enemy base field stops the players' projectiles
  FieldManager e(testConfig(), WorldGeometry(1000, 1000));
  auto enemyField = circleField(Vec2F(500, 100), 8);
  enemyField.team = EntityDamageTeam(TeamType::Enemy, 3);
  e.create(9, enemyField);
  EXPECT_TRUE(e.checkProjectile(Friendly, Vec2F(480, 100), Vec2F(495, 100)).isValid());
  EXPECT_FALSE(e.checkProjectile(EntityDamageTeam(TeamType::Enemy, 3), Vec2F(480, 100), Vec2F(495, 100)).isValid());
  // Other enemy team numbers fight each other in vanilla: blocked
  EXPECT_TRUE(e.checkProjectile(EntityDamageTeam(TeamType::Enemy, 4), Vec2F(480, 100), Vec2F(495, 100)).isValid());
}

TEST(ForceFieldTest, WorldWrap) {
  FieldManager m(testConfig(), WorldGeometry(1000, 1000));
  m.create(1, circleField(Vec2F(2, 100), 6));
  // Projectile at the far right edge flying right wraps into the field
  // The field covers [996, 1000) + [0, 8)
  auto hit = m.checkProjectile(Enemy, Vec2F(985, 100), Vec2F(994, 100));
  EXPECT_FALSE(hit.isValid());
  hit = m.checkProjectile(Enemy, Vec2F(992, 100), Vec2F(1001, 100));
  ASSERT_TRUE(hit.isValid());
  EXPECT_NEAR(hit->point[0], 995.75f, 1e-3f);
  auto fields = m.fieldsAt(Vec2F(998, 100));
  EXPECT_EQ(fields.size(), 1u);
}

TEST(ForceFieldTest, HostilesArePushedOut) {
  FieldManager m(testConfig(), WorldGeometry(1000, 1000));
  m.create(1, rectField(Vec2F(100, 100), Vec2F(20, 10)));
  // Enemy monster (radius 1) just inside the right side, walking left
  auto push = m.checkHostile(Enemy, Vec2F(109, 100), Vec2F(-5, 0), 1.0f);
  ASSERT_TRUE(push.isValid());
  EXPECT_NEAR(push->position[0], 111.05f, 1e-3f);
  EXPECT_NEAR(push->velocity[0], 10.0f, 1e-3f);
  // Body overlapping from outside counts as well
  EXPECT_TRUE(m.checkHostile(Enemy, Vec2F(110.5f, 100), Vec2F(), 1.0f).isValid());
  EXPECT_FALSE(m.checkHostile(Enemy, Vec2F(112, 100), Vec2F(), 1.0f).isValid());
  // Allies and passive critters stay
  EXPECT_FALSE(m.checkHostile(Friendly, Vec2F(100, 100), Vec2F(), 1.0f).isValid());
  EXPECT_FALSE(m.checkHostile(Passive, Vec2F(100, 100), Vec2F(), 1.0f).isValid());
  // blockHostiles off
  auto s = *m.settings(1);
  s.blockHostiles = false;
  m.configure(1, s);
  EXPECT_FALSE(m.checkHostile(Enemy, Vec2F(109, 100), Vec2F(), 1.0f).isValid());
}

TEST(ForceFieldTest, CapacitorDrainCollapseAndRestore) {
  FieldManager m(testConfig(), WorldGeometry(1000, 1000));
  double now = 0.0;
  auto id = m.create(1, circleField(Vec2F(100, 100), 10)).id;
  EXPECT_EQ(m.status(id).getString("state"), "online");
  EXPECT_DOUBLE_EQ(m.status(id).getDouble("charge"), 1000.0);

  // 10 damage x 4 J
  EXPECT_DOUBLE_EQ(m.absorb(id, 10, Vec2F(90, 100), now), 40.0);
  EXPECT_DOUBLE_EQ(m.status(id).getDouble("charge"), 960.0);
  // A zero damage projectile still costs min_hit_damage; a disruptor drains double
  EXPECT_DOUBLE_EQ(m.absorb(id, 0, Vec2F(90, 100), now), 4.0);
  EXPECT_DOUBLE_EQ(m.absorb(id, 10, Vec2F(90, 100), now, 2.0), 80.0);
  EXPECT_EQ(m.status(id).getUInt("hits"), 3u);
  m.takeEvents();

  // Sustained fire: drain estimate and time to collapse are reported
  for (int i = 0; i < 30; ++i) {
    m.absorb(id, 1, Vec2F(90, 100), now); // 4 J per step = 240 W
    run(m, Dt, now);
  }
  auto st = m.status(id);
  EXPECT_GT(st.getDouble("drainWatts"), 10.0);

  // Overload
  m.absorb(id, 1000, Vec2F(90, 100), now);
  st = m.status(id);
  EXPECT_EQ(st.getString("state"), "collapsed");
  EXPECT_EQ(st.getString("reason"), "overload");
  EXPECT_DOUBLE_EQ(st.getDouble("charge"), 0.0);
  auto events = m.takeEvents();
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].event.getString("type"), "collapsed");
  // Collapsed: nothing is blocked, hits are not absorbed
  EXPECT_FALSE(m.checkProjectile(Enemy, Vec2F(80, 100), Vec2F(95, 100)).isValid());
  EXPECT_DOUBLE_EQ(m.absorb(id, 10, Vec2F(90, 100), now), 0.0);

  // Free power recharges 100 W: 50% after 5 s, but the cooldown is 10 s
  run(m, 6.0, now);
  EXPECT_EQ(m.status(id).getString("state"), "collapsed");
  run(m, 4.1, now);
  EXPECT_EQ(m.status(id).getString("state"), "online");
  events = m.takeEvents();
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].event.getString("type"), "restored");
  EXPECT_TRUE(m.checkProjectile(Enemy, Vec2F(80, 100), Vec2F(95, 100)).isValid());
}

TEST(ForceFieldTest, ScriptPowerMode) {
  // No grid node: the idle draw comes out of the capacitor, the script feeds it
  FieldManager m(testConfig(), WorldGeometry(1000, 1000));
  double now = 0.0;
  auto settings = circleField(Vec2F(100, 100), 10, FieldPowerMode::Script);
  settings.idleWatts = 100.0;
  settings.initialCharge = 200.0;
  auto id = m.create(1, settings).id;
  run(m, 1.0, now);
  EXPECT_NEAR(m.status(id).getDouble("charge"), 100.0, 1e-6);
  EXPECT_TRUE(m.charge(id, 50.0));
  run(m, 1.4, now);
  EXPECT_EQ(m.status(id).getString("state"), "online");
  run(m, 0.2, now);
  auto st = m.status(id);
  EXPECT_EQ(st.getString("state"), "collapsed");
  EXPECT_EQ(st.getString("reason"), "depleted");

  // Grid mode without a grid node degrades to script mode, visibly
  auto gridSettings = circleField(Vec2F(300, 100), 10, FieldPowerMode::Grid);
  auto gid = m.create(2, gridSettings).id;
  run(m, 0.1, now, [](EntityId, double) -> Maybe<bool> { return {}; });
  EXPECT_EQ(m.status(gid).getString("power"), "grid");
  EXPECT_EQ(m.status(gid).getString("effectivePower"), "script");
}

TEST(ForceFieldTest, PowerGridInterplay) {
  PowerGridConfig gc;
  gc.enabled = true;
  gc.batchMargin = 0.0;
  PowerGrid grid(gc);
  EntityId const gen = 1;
  EntityId const fieldOwner = 2;
  PowerNodeRegistration g;
  g.type = PowerNodeType::Output;
  g.objectName = "gen";
  PowerNodeRegistration f;
  f.type = PowerNodeType::Input;
  f.objectName = "sb2_field_generator";
  f.requiredPower = 100;
  grid.addNode(gen, g, 0.0);
  grid.addNode(fieldOwner, f, 0.0);
  PowerNodeTopology tg;
  tg.entityId = gen;
  tg.position = Vec2I(0, 0);
  tg.links = {Vec2I(1, 0)};
  PowerNodeTopology tf;
  tf.entityId = fieldOwner;
  tf.position = Vec2I(1, 0);
  grid.setTopology({tg, tf});
  grid.setSupply(gen, 1000);

  FieldManager m(testConfig(), WorldGeometry(1000, 1000));
  auto settings = circleField(Vec2F(100, 100), 10, FieldPowerMode::Grid);
  settings.initialCharge = 500.0;
  auto id = m.create(fieldOwner, settings).id;

  double now = 0.0;
  auto request = [&](EntityId owner, double joules) -> Maybe<bool> {
    if (!grid.hasNode(owner))
      return {};
    return grid.request(owner, joules);
  };
  // Grid solves once a second, the field ticks every step
  auto runGrid = [&](double seconds) {
    int steps = (int)std::round(seconds / Dt);
    for (int i = 0; i < steps; ++i) {
      if (i % 60 == 0)
        grid.solve(now, 1.0);
      now += Dt;
      m.tickPower(Dt, now, request);
    }
  };

  runGrid(2.0);
  auto st = m.status(id);
  EXPECT_EQ(st.getString("effectivePower"), "grid");
  EXPECT_TRUE(st.getBool("powered"));
  EXPECT_NEAR(st.getDouble("charge"), 700.0, 5.0); // +100 W recharge
  EXPECT_NEAR(st.getDouble("idleWatts"), 20.0 + 0.5 * 2.0 * Constants::pi * 10.0, 1e-6);

  // Blackout: generator gone.  The capacitor carries the idle draw for the
  // grace time, then the field collapses with reason "power".
  m.takeEvents();
  grid.setSupply(gen, 0);
  runGrid(2.0);
  st = m.status(id);
  EXPECT_EQ(st.getString("state"), "collapsed");
  EXPECT_EQ(st.getString("reason"), "power");
  EXPECT_FALSE(st.getBool("powered"));
  auto events = m.takeEvents();
  ASSERT_GE(events.size(), 2u);
  EXPECT_EQ(events[0].event.getString("type"), "unpowered");
  EXPECT_EQ(events[1].event.getString("type"), "collapsed");
  double chargeAtCollapse = st.getDouble("charge");
  EXPECT_GT(chargeAtCollapse, 600.0); // a power collapse does not empty it

  // Power returns: the grid restores the shed node after its own
  // restore_delay, then the field waits power_restore_delay (3 s) more.
  grid.setSupply(gen, 1000);
  double returned = now;
  runGrid(3.0);
  EXPECT_EQ(m.status(id).getString("state"), "collapsed");
  double online = -1.0;
  for (int s = 0; s < 20 && online < 0.0; ++s) {
    runGrid(1.0);
    if (m.status(id).getString("state") == "online")
      online = now - returned;
  }
  std::cout << "[ sb2 F20 ] field back online " << online << " s after the generator returned" << std::endl;
  EXPECT_GT(online, 3.0);
  EXPECT_LT(online, 12.0);

  // Brownout of the field node (shed by the grid) behaves the same
  grid.setSupply(gen, 30); // below the idle draw of ~51 W
  runGrid(4.0);
  EXPECT_EQ(m.status(id).getString("state"), "collapsed");
  EXPECT_EQ(m.status(id).getString("reason"), "power");
}

TEST(ForceFieldTest, LimitsAndOverlap) {
  auto config = testConfig();
  config.maxFieldsPerWorld = 3;
  FieldManager m(config, WorldGeometry(1000, 1000));
  EXPECT_NE(m.create(1, circleField(Vec2F(100, 100), 10)).id, NullFieldId);
  auto r = m.create(2, circleField(Vec2F(115, 100), 10));
  EXPECT_EQ(r.id, NullFieldId);
  EXPECT_TRUE(r.error.contains("overlaps"));
  r = m.create(2, rectField(Vec2F(100, 115), Vec2F(10, 12)));
  EXPECT_EQ(r.id, NullFieldId); // rect touching the circle
  EXPECT_NE(m.create(2, rectField(Vec2F(100, 125), Vec2F(10, 12))).id, NullFieldId);
  r = m.create(3, circleField(Vec2F(300, 100), 100));
  EXPECT_TRUE(r.error.contains("max_radius"));
  EXPECT_NE(m.create(3, circleField(Vec2F(300, 100), 10)).id, NullFieldId);
  r = m.create(4, circleField(Vec2F(500, 100), 10));
  EXPECT_TRUE(r.error.contains("max_fields_per_world"));

  m.removeOwner(3);
  EXPECT_EQ(m.size(), 2u);
  EXPECT_NE(m.create(4, circleField(Vec2F(500, 100), 10)).id, NullFieldId);

  // Disabled config: nothing can be created
  FieldManager off(FieldManagerConfig(), WorldGeometry(1000, 1000));
  r = off.create(1, circleField(Vec2F(100, 100), 10));
  EXPECT_EQ(r.id, NullFieldId);
  EXPECT_TRUE(r.error.contains("disabled"));
}

TEST(ForceFieldTest, EnableDisable) {
  FieldManager m(testConfig(), WorldGeometry(1000, 1000));
  double now = 0.0;
  auto id = m.create(1, circleField(Vec2F(100, 100), 10)).id;
  EXPECT_TRUE(m.setEnabled(id, false, now));
  EXPECT_EQ(m.status(id).getString("state"), "disabled");
  EXPECT_FALSE(m.checkProjectile(Enemy, Vec2F(80, 100), Vec2F(95, 100)).isValid());
  EXPECT_TRUE(m.setEnabled(id, true, now));
  run(m, Dt, now);
  EXPECT_EQ(m.status(id).getString("state"), "online");
}

TEST(ForceFieldTest, ReplicationRoundTrip) {
  FieldManager server(testConfig(), WorldGeometry(1000, 1000));
  double now = 0.0;
  auto settings = circleField(Vec2F(100, 100), 10);
  settings.visual = JsonObject{{"style", "none"}};
  auto id = server.create(42, settings).id;
  auto dirty = server.takeDirtyOwners(now);
  ASSERT_EQ(dirty.size(), 1u);
  EXPECT_EQ(dirty[0], 42);
  auto replica = server.replicaFor(42);
  ASSERT_TRUE(replica.isType(Json::Type::Array));

  // Client: replica only (disabled config does not matter)
  FieldManager client(FieldManagerConfig(), WorldGeometry(1000, 1000));
  client.setReplica(42, replica);
  EXPECT_EQ(client.size(), 1u);
  auto hit = client.checkProjectile(Enemy, Vec2F(80, 100), Vec2F(95, 100));
  ASSERT_TRUE(hit.isValid());
  EXPECT_EQ(hit->field, id);
  EXPECT_EQ(hit->owner, 42);
  auto views = client.viewsOwnedBy(42);
  ASSERT_EQ(views.size(), 1u);
  EXPECT_EQ(views[0].visual.getString("style"), "none");
  EXPECT_FLOAT_EQ(views[0].fraction, 1.0f);

  // Small charge changes are rate limited, state changes are immediate
  server.absorb(id, 2, Vec2F(90, 100), now); // 0.8%
  now += 0.01;
  EXPECT_TRUE(server.takeDirtyOwners(now).empty());
  server.absorb(id, 200, Vec2F(90, 100), now);
  now += 0.3;
  EXPECT_EQ(server.takeDirtyOwners(now).size(), 1u);
  server.absorb(id, 10000, Vec2F(90, 100), now);
  now += 0.01;
  EXPECT_EQ(server.takeDirtyOwners(now).size(), 1u);
  client.setReplica(42, server.replicaFor(42));
  EXPECT_FALSE(client.checkProjectile(Enemy, Vec2F(80, 100), Vec2F(95, 100)).isValid());
  EXPECT_EQ(client.viewsOwnedBy(42)[0].state, FieldState::Collapsed);

  // Removal replicates as null
  server.remove(id);
  auto owners = server.takeDirtyOwners(now + 1.0);
  ASSERT_EQ(owners.size(), 1u);
  EXPECT_TRUE(server.replicaFor(42).isNull());
  client.setReplica(42, server.replicaFor(42));
  EXPECT_EQ(client.size(), 0u);
}

TEST(ForceFieldTest, CheckCost) {
  // Cost of the per step projectile test: max_fields_per_world fields and N
  // projectiles in their query regions, each moving one step (~1.5 tiles).
  auto config = testConfig();
  FieldManager m(config, WorldGeometry(4000, 1000));
  for (int i = 0; i < 8; ++i) {
    if (i % 2 == 0)
      m.create(i + 1, circleField(Vec2F(200.0f + i * 100.0f, 500), 20));
    else
      m.create(i + 1, rectField(Vec2F(200.0f + i * 100.0f, 500), Vec2F(40, 30)));
  }
  RandomSource rand(1234);
  for (int n : {100, 1000, 5000}) {
    List<pair<Vec2F, Vec2F>> segments;
    for (int i = 0; i < n; ++i) {
      Vec2F a(rand.randf(150.0f, 1050.0f), rand.randf(460.0f, 540.0f));
      Vec2F b = a + Vec2F::withAngle(rand.randf(0.0f, 2.0f * Constants::pi), 1.5f);
      segments.append({a, b});
    }
    int const rounds = 100;
    size_t hits = 0;
    auto start = Time::monotonicMicroseconds();
    for (int k = 0; k < rounds; ++k) {
      for (auto const& s : segments)
        hits += m.checkProjectile(k % 2 ? Enemy : Friendly, s.first, s.second).isValid() ? 1 : 0;
    }
    double perStep = double(Time::monotonicMicroseconds() - start) / rounds;
    std::cout << "[ sb2 F20 ] 8 fields, " << n << " projectiles: " << perStep << " us per step ("
              << (perStep * 1000.0 / n) << " ns per projectile, " << hits / rounds << " crossings)" << std::endl;
    EXPECT_LT(perStep, 20000.0);
  }

  // Power tick for 8 fields
  double now = 0.0;
  auto start = Time::monotonicMicroseconds();
  for (int k = 0; k < 1000; ++k) {
    now += Dt;
    m.tickPower(Dt, now, [](EntityId, double) -> Maybe<bool> { return true; });
  }
  std::cout << "[ sb2 F20 ] power tick, 8 fields: " << double(Time::monotonicMicroseconds() - start) / 1000.0 << " us per step" << std::endl;
}

TEST(ForceFieldTest, ForkAssetsKeepFieldsOff) {
  auto assets = Root::singleton().assets();
  auto config = FieldManagerConfig::fromJson(assets->json("/configs/sb2_fields.config"));
  EXPECT_FALSE(config.enabled);
  EXPECT_EQ(config.maxFieldsPerWorld, 8u);

  WorldServer world(Vec2U(256, 256), File::ephemeralFile());
  ASSERT_TRUE((bool)world.fieldManager());
  EXPECT_FALSE(world.fieldManager()->enabled());
  for (int i = 0; i < 10; ++i)
    world.update(1.0f / 60.0f);
  EXPECT_EQ(world.fieldManager()->size(), 0u);
}

TEST(ForceFieldTest, WorldServerStopsProjectiles) {
  // End to end on a real WorldServer: the hook after the entity update stops
  // a hostile server mastered projectile at the boundary and drains the field;
  // an allied one passes.
  WorldServer world(Vec2U(256, 256), File::ephemeralFile());
  world.generateRegion(RectI(64, 96, 192, 160));
  auto fields = make_shared<FieldManager>(testConfig(), WorldGeometry(256, 256));
  world.setFieldManager(fields);
  auto id = fields->create(999999, circleField(Vec2F(128, 128), 8)).id;
  ASSERT_NE(id, NullFieldId);

  auto shoot = [&](String const& team, float x) {
    auto projectile = Root::singleton().projectileDatabase()->createProjectile("standardbullet",
        JsonObject{{"damageTeam", JsonObject{{"type", team}}}, {"power", 10}, {"timeToLive", 3.0}});
    projectile->setInitialPosition(Vec2F(x, 128));
    projectile->setInitialVelocity(Vec2F(60, 0));
    world.addEntity(projectile);
    return projectile;
  };

  auto hostile = shoot("enemy", 100);
  Maybe<Vec2F> lastPosition;
  for (int i = 0; i < 60 && hostile->inWorld(); ++i) {
    lastPosition = hostile->position();
    world.update(1.0f / 60.0f);
  }
  EXPECT_FALSE(hostile->inWorld());
  auto status = fields->status(id);
  EXPECT_EQ(status.getUInt("hits"), 1u);
  EXPECT_NEAR(status.getDouble("charge"), 1000.0 - 40.0, 2.0); // 10 damage x 4 J, + free recharge
  ASSERT_TRUE(status.contains("lastHit"));
  EXPECT_NEAR(status.get("lastHit").getFloat(0), 119.75f, 0.5f);

  auto ally = shoot("friendly", 100);
  bool wasInside = false;
  for (int i = 0; i < 30 && ally->inWorld(); ++i) {
    world.update(1.0f / 60.0f);
    if (ally->inWorld() && std::fabs(ally->position()[0] - 128.0f) < 6.0f)
      wasInside = true;
  }
  EXPECT_TRUE(wasInside);
  EXPECT_EQ(fields->status(id).getUInt("hits"), 1u);
}

TEST(ForceFieldTest, WorldServerPushesHostileMonsters) {
  WorldServer world(Vec2U(256, 256), File::ephemeralFile());
  world.generateRegion(RectI(64, 96, 192, 160));
  auto fields = make_shared<FieldManager>(testConfig(), WorldGeometry(256, 256));
  world.setFieldManager(fields);
  auto settings = rectField(Vec2F(128, 128), Vec2F(20, 20));
  auto id = fields->create(999999, settings).id;
  ASSERT_NE(id, NullFieldId);

  auto monsters = Root::singleton().monsterDatabase();
  auto monster = monsters->createMonster(monsters->randomMonster("gleap"), 1.0f, JsonObject{{"damageTeamType", "enemy"}});
  monster->setPosition(Vec2F(130, 128));
  world.addEntity(monster);
  world.update(1.0f / 60.0f);
  if (monster->getTeam().type != TeamType::Enemy)
    GTEST_SKIP() << "test monster is not on the enemy team";
  for (int i = 0; i < 5; ++i)
    world.update(1.0f / 60.0f);
  // Out of the 20 x 20 box (half 10) plus its body
  Vec2F d = world.geometry().diff(monster->position(), Vec2F(128, 128));
  EXPECT_TRUE(std::fabs(d[0]) >= 10.0f || std::fabs(d[1]) >= 10.0f) << d[0] << ", " << d[1];
  EXPECT_GE(fields->pushedActors(), 1u);
}

TEST(ForceFieldTest, WorldServerCost) {
  // Cost of the whole world hook (entity queries, crossing tests, blocking,
  // replication) as reported in the log map, with N projectiles flying
  // around 4 fields.
  for (int n : {200, 1000}) {
    WorldServer world(Vec2U(256, 256), File::ephemeralFile());
    world.generateRegion(RectI(0, 64, 256, 192));
    auto fields = make_shared<FieldManager>(testConfig(), WorldGeometry(256, 256));
    world.setFieldManager(fields);
    for (int i = 0; i < 4; ++i)
      fields->create(900000 + i, circleField(Vec2F(40.0f + i * 55.0f, 128), 12));

    RandomSource rand(99);
    auto projectiles = Root::singleton().projectileDatabase();
    for (int i = 0; i < n; ++i) {
      auto projectile = projectiles->createProjectile("standardbullet",
          JsonObject{{"damageTeam", JsonObject{{"type", i % 2 ? "enemy" : "friendly"}}}, {"power", 5}, {"timeToLive", 5.0}});
      projectile->setInitialPosition(Vec2F(rand.randf(10.0f, 246.0f), rand.randf(100.0f, 156.0f)));
      projectile->setInitialVelocity(Vec2F::withAngle(rand.randf(0.0f, 2.0f * Constants::pi), 40.0f));
      world.addEntity(projectile);
    }

    double total = 0.0;
    int samples = 0;
    String last;
    for (int step = 0; step < 30; ++step) {
      world.update(1.0f / 60.0f);
      for (auto const& p : LogMap::getValues()) {
        if (p.first.endsWith("_fields")) {
          last = p.second;
          auto parts = p.second.split(", ");
          total += lexicalCast<double>(parts.last().split(" ")[0]);
          ++samples;
        }
      }
    }
    ASSERT_GT(samples, 0);
    std::cout << "[ sb2 F20 ] world hook, 4 fields, " << n << " projectiles spawned: " << total / samples
              << " us per step on average (last: " << last << ")" << std::endl;
    EXPECT_GT(fields->blockedProjectiles(), 0u);
    EXPECT_LT(total / samples, 20000.0);
  }
}
