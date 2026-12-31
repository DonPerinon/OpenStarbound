// sb2 fork tests for F11 (NPC damage bar status property) and F12 (entityDeath event data).
#include "StarEntityDeathEvent.hpp"
#include "StarDamageBarEntity.hpp"

#include "gtest/gtest.h"

using namespace Star;

TEST(Sb2DamageBarTest, StatusPropertyParsing) {
  EXPECT_EQ(String(DamageBarStatusProperty), String("damageBar"));
  // Unset property keeps vanilla behaviour.
  EXPECT_EQ(damageBarFromStatusProperty(Json(), DamageBarType::Default), DamageBarType::Default);
  EXPECT_EQ(damageBarFromStatusProperty(Json("Special"), DamageBarType::Default), DamageBarType::Special);
  EXPECT_EQ(damageBarFromStatusProperty(Json("None"), DamageBarType::Default), DamageBarType::None);
  EXPECT_EQ(damageBarFromStatusProperty(Json("Default"), DamageBarType::Special), DamageBarType::Default);
  // Names are case-insensitive like monster.setDamageBar.
  EXPECT_EQ(damageBarFromStatusProperty(Json("special"), DamageBarType::Default), DamageBarType::Special);
  // Garbage never crashes and falls back.
  EXPECT_EQ(damageBarFromStatusProperty(Json("Boss"), DamageBarType::Default), DamageBarType::Default);
  EXPECT_EQ(damageBarFromStatusProperty(Json(""), DamageBarType::Default), DamageBarType::Default);
  EXPECT_EQ(damageBarFromStatusProperty(Json(3), DamageBarType::Default), DamageBarType::Default);
  EXPECT_EQ(damageBarFromStatusProperty(JsonObject{{"a", 1}}, DamageBarType::None), DamageBarType::None);
}

static DamageNotification hit(EntityId source, EntityId target, float healthLost, HitType type, String kind = "default") {
  return DamageNotification(source, target, Vec2F(), healthLost, healthLost, type, kind, "flesh");
}

TEST(Sb2EntityDeathTest, KillBlowWins) {
  EntityKillTracker tracker;
  tracker.record(hit(10, 50, 5, HitType::Hit, "axe"));
  tracker.record(hit(11, 50, 5, HitType::Kill, "bow"));
  tracker.record(hit(12, 50, 5, HitType::Hit, "fire"));
  auto killer = tracker.killer(50);
  ASSERT_TRUE(killer.isValid());
  EXPECT_EQ(killer->entityId, 11);
  EXPECT_EQ(killer->damageSourceKind, String("bow"));
}

TEST(Sb2EntityDeathTest, LastAttackerFallback) {
  EntityKillTracker tracker;
  tracker.record(hit(10, 50, 5, HitType::Hit));
  tracker.record(hit(11, 50, 0, HitType::ShieldHit)); // no health lost, ignored
  tracker.record(hit(NullEntityId, 50, 5, HitType::Kill)); // environment, ignored
  tracker.record(hit(50, 50, 5, HitType::Hit)); // self damage, ignored
  auto killer = tracker.killer(50);
  ASSERT_TRUE(killer.isValid());
  EXPECT_EQ(killer->entityId, 10);
}

TEST(Sb2EntityDeathTest, NoKillerAndForget) {
  EntityKillTracker tracker;
  tracker.record(hit(NullEntityId, 50, 5, HitType::Kill));
  EXPECT_FALSE(tracker.killer(50).isValid());
  EXPECT_EQ(tracker.size(), 0u);

  tracker.record(hit(10, 51, 5, HitType::Hit));
  tracker.record(hit(10, 52, 5, HitType::Hit));
  EXPECT_EQ(tracker.size(), 2u);
  tracker.forget(51);
  EXPECT_FALSE(tracker.killer(51).isValid());
  EXPECT_TRUE(tracker.killer(52).isValid());
  EXPECT_EQ(tracker.size(), 1u);
}

TEST(Sb2EntityDeathTest, ReportedTypes) {
  EXPECT_TRUE(entityDeathReported(EntityType::Monster));
  EXPECT_TRUE(entityDeathReported(EntityType::Npc));
  EXPECT_FALSE(entityDeathReported(EntityType::Player));
  EXPECT_FALSE(entityDeathReported(EntityType::Object));
  EXPECT_FALSE(entityDeathReported(EntityType::Projectile));
}

TEST(Sb2EntityDeathTest, EventJson) {
  EntityDeathEvent event;
  event.entityId = -65530;
  event.entityType = EntityType::Npc;
  event.typeName = "sb2_commander";
  event.uniqueId = String("sb2_kruul");
  event.position = Vec2F(100.5f, 200);
  event.worldId = "CelestialWorld:1:2:3:4";
  event.killerId = 7;
  event.killerType = EntityType::Player;
  event.killerUniqueId = String("abcdef");
  event.damageSourceKind = String("broadsword");

  Json json = event.toJson();
  EXPECT_EQ(json.getInt("entityId"), -65530);
  EXPECT_EQ(json.getString("entityType"), "npc");
  EXPECT_EQ(json.getString("typeName"), "sb2_commander");
  EXPECT_EQ(json.getString("uniqueId"), "sb2_kruul");
  EXPECT_EQ(json.get("position"), JsonArray({100.5f, 200.0f}));
  EXPECT_EQ(json.getString("worldId"), "CelestialWorld:1:2:3:4");
  EXPECT_EQ(json.getInt("killerId"), 7);
  EXPECT_EQ(json.getString("killerType"), "player");
  EXPECT_EQ(json.getString("killerUniqueId"), "abcdef");
  EXPECT_EQ(json.getString("damageSourceKind"), "broadsword");
}

TEST(Sb2EntityDeathTest, EventJsonOmitsUnknown) {
  EntityDeathEvent event;
  event.entityId = 3;
  event.entityType = EntityType::Monster;
  event.typeName = "poptop";
  event.worldId = "InstanceWorld:foo";
  Json json = event.toJson();
  EXPECT_EQ(json.getString("entityType"), "monster");
  EXPECT_FALSE(json.contains("uniqueId"));
  EXPECT_FALSE(json.contains("killerId"));
  EXPECT_FALSE(json.contains("killerType"));
  EXPECT_FALSE(json.contains("killerUniqueId"));
  EXPECT_FALSE(json.contains("damageSourceKind"));
}
