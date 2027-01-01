// sb2: F64 tests. Npcs and monsters put to sleep with
// WorldServer::setEntitiesDormant are not updated, cannot be hit, are left
// out of script queries, refuse interaction and messages, are not sent to
// clients (hidden), keep their full state and are awake again after wake,
// wakeAfter, save + reload, unload + reload and removal.

#include "StarWorldServer.hpp"
#include "StarWorldTemplate.hpp"
#include "StarWorldClientState.hpp"
#include "StarNetPackets.hpp"
#include "StarNpc.hpp"
#include "StarNpcDatabase.hpp"
#include "StarMonster.hpp"
#include "StarMonsterDatabase.hpp"
#include "StarObject.hpp"
#include "StarObjectDatabase.hpp"
#include "StarProjectile.hpp"
#include "StarProjectileDatabase.hpp"
#include "StarStatusController.hpp"
#include "StarMaterialDatabase.hpp"
#include "StarWorldLuaBindings.hpp"
#include "StarLua.hpp"
#include "StarRoot.hpp"
#include "StarFile.hpp"

#include "gtest/gtest.h"

using namespace Star;

namespace {

float const Dt = 1.0f / 60.0f;
RectI const Area(64, 64, 192, 192);

WorldServer::DormancyOptions sleepOptions(String tag = "test", double wakeAfter = 1800.0, bool hidden = true) {
  WorldServer::DormancyOptions options;
  options.tag = std::move(tag);
  options.wakeAfter = wakeAfter;
  options.hidden = hidden;
  return options;
}

void runTicks(WorldServer& world, int ticks) {
  for (int i = 0; i < ticks; ++i)
    world.update(Dt);
}

NpcPtr addNpc(WorldServer& world, Vec2F const& position, String const& typeName = "villager", uint64_t seed = 12345) {
  auto npcDatabase = Root::singleton().npcDatabase();
  auto npc = npcDatabase->createNpc(npcDatabase->generateNpcVariant("human", typeName, 1.0f, seed, JsonObject{{"persistent", true}}));
  npc->setPosition(position);
  world.addEntity(npc);
  return npc;
}

MonsterPtr addMonster(WorldServer& world, Vec2F const& position) {
  auto monsterDatabase = Root::singleton().monsterDatabase();
  auto monster = monsterDatabase->createMonster(monsterDatabase->randomMonster("poptop"), 1.0f);
  monster->setPosition(position);
  world.addEntity(monster);
  return monster;
}

// A floor of dirt from x 64 to 192 at y 99, so npcs standing at y ~102 do
// not fall; entities placed high above fall under gravity.
void addFloor(WorldServer& world) {
  auto materials = Root::singleton().materialDatabase();
  MaterialId dirt = materials->materialId("dirt");
  for (int x = Area.xMin(); x < Area.xMax(); ++x) {
    ServerTile* tile = world.modifyServerTile({x, 99});
    ASSERT_TRUE(tile);
    tile->foreground = dirt;
    tile->background = dirt;
    tile->updateCollision(materials->materialCollisionKind(dirt));
  }
}

bool queried(WorldServer& world, EntityId id) {
  for (auto const& entity : world.entityQuery(RectF(Area)))
    if (entity->entityId() == id)
      return true;
  return false;
}

}

TEST(Sb2EntityDormancy, SleepFreezesAndWakeResumes) {
  WorldServer world(Vec2U(256, 256), File::ephemeralFile());
  world.generateRegion(Area);
  ASSERT_GT(world.gravity(Vec2F(120, 160)), 0.0f);

  // both in the air: awake entities fall
  auto awake = addNpc(world, Vec2F(100.0f, 170.0f), "villager", 1);
  auto sleeper = addNpc(world, Vec2F(120.0f, 170.0f), "villager", 2);
  auto monster = addMonster(world, Vec2F(140.0f, 170.0f));

  auto result = world.setEntitiesDormant({sleeper->entityId(), monster->entityId()}, true, sleepOptions());
  EXPECT_EQ(result.ok, List<EntityId>({sleeper->entityId(), monster->entityId()}));
  EXPECT_TRUE(result.skipped.empty());
  EXPECT_TRUE(world.hasDormantEntities());
  EXPECT_TRUE(world.isEntityDormant(sleeper->entityId()));
  EXPECT_TRUE(world.isEntityDormant(monster->entityId()));
  EXPECT_FALSE(world.isEntityDormant(awake->entityId()));

  Json sleeperStore = sleeper->diskStore();
  Json monsterStore = monster->diskStore();
  Vec2F sleeperPos = sleeper->position();
  Vec2F monsterPos = monster->position();

  runTicks(world, 60);

  EXPECT_LT(awake->position()[1], 169.0f);
  EXPECT_EQ(sleeper->position(), sleeperPos);
  EXPECT_EQ(monster->position(), monsterPos);
  // full state untouched while dormant
  EXPECT_EQ(sleeper->diskStore(), sleeperStore);
  EXPECT_EQ(monster->diskStore(), monsterStore);

  auto woken = world.setEntitiesDormant({sleeper->entityId(), monster->entityId()}, false, {});
  EXPECT_EQ(woken.ok.size(), 2u);
  EXPECT_FALSE(world.hasDormantEntities());
  EXPECT_FALSE(world.isEntityDormant(sleeper->entityId()));

  runTicks(world, 60);
  EXPECT_LT(sleeper->position()[1], sleeperPos[1] - 1.0f);
  EXPECT_LT(monster->position()[1], monsterPos[1] - 1.0f);
  // same entity, same unique state carried over
  EXPECT_EQ(world.entity(sleeper->entityId()), sleeper);
}

TEST(Sb2EntityDormancy, SkipsAndIdempotence) {
  WorldServer world(Vec2U(256, 256), File::ephemeralFile());
  world.generateRegion(Area);
  addFloor(world);

  auto npc = addNpc(world, Vec2F(112.0f, 102.0f));
  auto chair = Root::singleton().objectDatabase()->createObject("woodenchair");
  chair->setTilePosition(Vec2I(100, 100));
  world.addEntity(chair);

  auto result = world.setEntitiesDormant({npc->entityId(), chair->entityId(), 987654, npc->entityId()}, true, sleepOptions("a"));
  EXPECT_EQ(result.ok, List<EntityId>({npc->entityId()}));
  ASSERT_EQ(result.skipped.size(), 2u);
  EXPECT_EQ(result.skipped[0], make_pair(chair->entityId(), String("kind:object")));
  EXPECT_EQ(result.skipped[1], make_pair(EntityId(987654), String("not_found")));
  EXPECT_FALSE(world.isEntityDormant(chair->entityId()));

  // sleeping again replaces the options
  EXPECT_EQ(world.setEntitiesDormant({npc->entityId()}, true, sleepOptions("b", 100.0, false)).ok.size(), 1u);
  EXPECT_EQ(world.dormantEntities(String("a")), List<EntityId>());
  EXPECT_EQ(world.dormantEntities(String("b")), List<EntityId>({npc->entityId()}));
  EXPECT_EQ(world.dormantEntities(), List<EntityId>({npc->entityId()}));
  auto info = world.dormancyInfo(npc->entityId());
  ASSERT_TRUE(info.isValid());
  EXPECT_EQ(info->getString("tag"), "b");
  EXPECT_FALSE(info->getBool("hidden"));
  EXPECT_NEAR(info->getDouble("wakeIn"), 100.0, 0.001);

  // waking an awake entity is ok
  EXPECT_EQ(world.setEntitiesDormant({npc->entityId()}, false, {}).ok.size(), 1u);
  EXPECT_EQ(world.setEntitiesDormant({npc->entityId()}, false, {}).ok.size(), 1u);
  EXPECT_FALSE(world.dormancyInfo(npc->entityId()).isValid());
}

TEST(Sb2EntityDormancy, OptionsValidation) {
  auto defaults = WorldServer::parseDormancyOptions(Json());
  EXPECT_EQ(defaults.wakeAfter, 1800.0);
  EXPECT_EQ(defaults.tag, "");
  EXPECT_TRUE(defaults.hidden);

  auto parsed = WorldServer::parseDormancyOptions(JsonObject{{"wakeAfter", 99999}, {"tag", "sb2_asl_1"}, {"hidden", false}});
  EXPECT_EQ(parsed.wakeAfter, WorldServer::DormancyMaxWakeAfter);
  EXPECT_EQ(parsed.tag, "sb2_asl_1");
  EXPECT_FALSE(parsed.hidden);

  EXPECT_ANY_THROW(WorldServer::parseDormancyOptions(JsonObject{{"wakeAfter", 0}}));
  EXPECT_ANY_THROW(WorldServer::parseDormancyOptions(JsonObject{{"wakeAfter", -5}}));
  EXPECT_ANY_THROW(WorldServer::parseDormancyOptions(JsonObject{{"wakeAfter", "10"}}));
  EXPECT_ANY_THROW(WorldServer::parseDormancyOptions(JsonObject{{"tag", 5}}));
  EXPECT_ANY_THROW(WorldServer::parseDormancyOptions(JsonObject{{"hidden", 1}}));
  EXPECT_ANY_THROW(WorldServer::parseDormancyOptions(JsonObject{{"wakeafter", 10}}));
  EXPECT_ANY_THROW(WorldServer::parseDormancyOptions(JsonArray{1}));
}

TEST(Sb2EntityDormancy, NotDamagedNotQueriedNoInteraction) {
  WorldServer world(Vec2U(256, 256), File::ephemeralFile());
  world.generateRegion(Area);
  addFloor(world);

  auto awake = addNpc(world, Vec2F(100.0f, 102.0f), "villager", 1);
  auto sleeper = addNpc(world, Vec2F(140.0f, 102.0f), "villager", 2);
  auto merchant = addNpc(world, Vec2F(160.0f, 102.0f), "merchant", 3);
  runTicks(world, 5);

  // an awake merchant opens its shop
  InteractRequest request{NullEntityId, merchant->position(), merchant->entityId(), merchant->position()};
  auto awakeAction = world.interact(request).result();
  ASSERT_TRUE(awakeAction.isValid());
  EXPECT_NE(awakeAction->type, InteractActionType::None);

  world.setEntitiesDormant({sleeper->entityId(), merchant->entityId()}, true, sleepOptions());

  // interaction and messages are refused
  auto dormantAction = world.interact(request).result();
  ASSERT_TRUE(dormantAction.isValid());
  EXPECT_EQ(dormantAction->type, InteractActionType::None);
  auto message = world.sendEntityMessage(merchant->entityId(), "sb2_f64_test");
  EXPECT_TRUE(message.failed());
  EXPECT_EQ(message.error().value(), String("Entity is dormant"));

  // C++ queries still see it (engine internals, saving), script queries not
  EXPECT_TRUE(queried(world, sleeper->entityId()));

  auto engine = LuaEngine::create();
  auto context = engine->createContext();
  context.setCallbacks("world", LuaBindings::makeWorldCallbacks(&world));
  context.load(R"SCRIPT(
      function count(includeDormant)
        local opts = includeDormant and { includeDormant = true } or nil
        return #world.npcQuery({128, 110}, 100, opts), #world.entityQuery({64, 64}, {192, 192}, { includedTypes = {"npc"}, includeDormant = includeDormant })
      end
      function sleepAll(ids, opts)
        return world.setEntitiesDormant(ids, true, opts)
      end
      function state(id)
        return world.isEntityDormant(id), #world.dormantEntities(), #world.dormantEntities("test"), world.entityDormancy(id)
      end
    )SCRIPT");
  auto counts = context.invokePath<LuaTupleReturn<int, int>>("count", false);
  EXPECT_EQ(std::get<0>(counts), 1);
  EXPECT_EQ(std::get<1>(counts), 1);
  counts = context.invokePath<LuaTupleReturn<int, int>>("count", true);
  EXPECT_EQ(std::get<0>(counts), 3);
  EXPECT_EQ(std::get<1>(counts), 3);

  auto state = context.invokePath<LuaTupleReturn<bool, int, int, Json>>("state", sleeper->entityId());
  EXPECT_TRUE(std::get<0>(state));
  EXPECT_EQ(std::get<1>(state), 2);
  EXPECT_EQ(std::get<2>(state), 2);
  EXPECT_EQ(std::get<3>(state).getString("tag"), "test");

  auto luaResult = context.invokePath<Json>("sleepAll", JsonArray{Json(awake->entityId()), Json(987654)}, JsonObject{{"tag", "lua"}});
  EXPECT_EQ(luaResult.getArray("ok"), JsonArray{Json(awake->entityId())});
  EXPECT_EQ(luaResult.getArray("skipped"), JsonArray{Json(JsonArray{Json(987654), Json("not_found")})});
  EXPECT_ANY_THROW(context.invokePath<Json>("sleepAll", JsonArray{Json(awake->entityId())}, JsonObject{{"wakeAfter", -1}}));
  world.setEntitiesDormant({awake->entityId()}, false, {});

  // indiscriminate damage in a wide area: the awake npc is hurt, the dormant not
  float awakeHealth = awake->statusController()->resource("health");
  float sleeperHealth = sleeper->statusController()->resource("health");
  auto projectileDatabase = Root::singleton().projectileDatabase();
  for (auto target : {awake, sleeper}) {
    auto projectile = projectileDatabase->createProjectile("standardbullet", JsonObject{
        {"damageTeam", JsonObject{{"type", "indiscriminate"}}},
        {"power", 10},
        {"speed", 0},
        {"timeToLive", 0.5},
        {"damageKind", "default"},
        {"piercing", true}
      });
    projectile->setInitialPosition(target->position());
    world.addEntity(projectile);
  }
  runTicks(world, 10);
  EXPECT_LT(awake->statusController()->resource("health"), awakeHealth);
  EXPECT_EQ(sleeper->statusController()->resource("health"), sleeperHealth);
}

TEST(Sb2EntityDormancy, WakeAfterAndRemoval) {
  WorldServer world(Vec2U(256, 256), File::ephemeralFile());
  world.generateRegion(Area);
  addFloor(world);

  auto a = addNpc(world, Vec2F(100.0f, 102.0f), "villager", 1);
  auto b = addNpc(world, Vec2F(120.0f, 102.0f), "villager", 2);
  auto c = addNpc(world, Vec2F(140.0f, 102.0f), "villager", 3);

  world.setEntitiesDormant({a->entityId()}, true, sleepOptions("short", 0.5));
  world.setEntitiesDormant({b->entityId(), c->entityId()}, true, sleepOptions("long"));
  runTicks(world, 20);
  EXPECT_TRUE(world.isEntityDormant(a->entityId()));
  runTicks(world, 20);
  EXPECT_FALSE(world.isEntityDormant(a->entityId()));
  EXPECT_EQ(world.dormantEntities(), List<EntityId>({b->entityId(), c->entityId()}));

  // removed and killed while dormant: forgotten, nothing breaks
  EntityId bId = b->entityId();
  world.removeEntity(bId, false);
  world.removeEntity(c->entityId(), true);
  EXPECT_FALSE(world.hasDormantEntities());
  EXPECT_FALSE(world.isEntityDormant(bId));
  runTicks(world, 5);

  // an id reused by a new entity is never dormant
  world.setEntitiesDormant({a->entityId()}, true, sleepOptions());
  EntityId aId = a->entityId();
  world.removeEntity(aId, false);
  auto reuse = Root::singleton().npcDatabase()->createNpc(
      Root::singleton().npcDatabase()->generateNpcVariant("human", "villager", 1.0f, 4, JsonObject{{"persistent", true}}));
  reuse->setPosition(Vec2F(100.0f, 102.0f));
  world.addEntity(reuse, aId);
  ASSERT_EQ(reuse->entityId(), aId);
  EXPECT_FALSE(world.isEntityDormant(aId));
  runTicks(world, 2);
  EXPECT_FALSE(world.hasDormantEntities());
}

TEST(Sb2EntityDormancy, SavedAwakeAndUnloadWakes) {
  String path = File::temporaryFileName();
  String const uniqueId = "sb2_f64_test_merchant";
  Json storedWhileDormant;
  {
    WorldServer world(make_shared<WorldTemplate>(Vec2U(256, 256)), File::open(path, IOMode::ReadWrite | IOMode::Truncate));
    world.generateRegion(Area);
    addFloor(world);
    auto npc = addNpc(world, Vec2F(112.0f, 102.0f), "merchant", 7);
    npc->setUniqueId(uniqueId);
    runTicks(world, 5);
    world.setEntitiesDormant({npc->entityId()}, true, sleepOptions());
    runTicks(world, 5);
    storedWhileDormant = npc->diskStore();
    EXPECT_TRUE(world.isEntityDormant(npc->entityId()));
    // the world is saved and closed with the npc dormant
  }
  {
    WorldServer world(File::open(path, IOMode::ReadWrite));
    world.generateRegion(Area);
    EXPECT_FALSE(world.hasDormantEntities());
    EntityId id = world.loadUniqueEntity(uniqueId);
    ASSERT_NE(id, NullEntityId);
    auto npc = as<Npc>(world.entity(id));
    ASSERT_TRUE(npc);
    EXPECT_FALSE(world.isEntityDormant(id));
    // stored exactly as it was while dormant (nothing dormancy related)
    EXPECT_EQ(npc->diskStore(), storedWhileDormant);
    EXPECT_EQ(world.sendEntityMessage(id, "sb2_f64_test").error().value(), String("Message not handled by entity"));

    // unload with a dormant entity, then load again: awake
    world.setEntitiesDormant({id}, true, sleepOptions());
    world.unloadAll(true);
    EXPECT_FALSE(world.entity(id));
    world.generateRegion(Area);
    EntityId again = world.loadUniqueEntity(uniqueId);
    ASSERT_NE(again, NullEntityId);
    EXPECT_FALSE(world.isEntityDormant(again));
    runTicks(world, 2);
    EXPECT_FALSE(world.hasDormantEntities());
  }
  File::remove(path);
}

TEST(Sb2EntityDormancy, HiddenFromClients) {
  WorldServer world(Vec2U(256, 256), File::ephemeralFile());
  world.generateRegion(Area);
  addFloor(world);

  auto visible = addNpc(world, Vec2F(100.0f, 102.0f), "villager", 1);
  auto hidden = addNpc(world, Vec2F(120.0f, 102.0f), "villager", 2);
  auto frozen = addNpc(world, Vec2F(140.0f, 102.0f), "villager", 3);
  world.setEntitiesDormant({hidden->entityId()}, true, sleepOptions("h"));
  world.setEntitiesDormant({frozen->entityId()}, true, sleepOptions("f", 1800.0, false));

  // a client joins while they are dormant
  ConnectionId const clientId = 1;
  ASSERT_TRUE(world.addClient(clientId, SpawnTargetPosition(Vec2F(120.0f, 102.0f)), true, false, NetCompatibilityRules(), {}));
  WorldClientState clientState;
  clientState.setWindow(RectI(70, 70, 180, 140));
  world.handleIncomingPackets(clientId, {
      make_shared<WorldStartAcknowledgePacket>(),
      make_shared<WorldClientStateUpdatePacket>(clientState.writeDelta())
    });

  auto collect = [&](HashSet<EntityId>& created, HashMap<EntityId, bool>& destroyed) {
    created.clear();
    destroyed.clear();
    world.update(Dt);
    for (auto const& packet : world.getOutgoingPackets(clientId)) {
      if (auto create = as<EntityCreatePacket>(packet))
        created.add(create->entityId);
      else if (auto destroy = as<EntityDestroyPacket>(packet))
        destroyed[destroy->entityId] = destroy->death;
    }
  };

  HashSet<EntityId> created;
  HashMap<EntityId, bool> destroyed;
  collect(created, destroyed);
  EXPECT_TRUE(created.contains(visible->entityId()));
  EXPECT_FALSE(created.contains(hidden->entityId()));
  EXPECT_TRUE(created.contains(frozen->entityId()));

  // waking sends it; sleeping an entity the client has removes it without death
  world.setEntitiesDormant({hidden->entityId()}, false, {});
  world.setEntitiesDormant({visible->entityId()}, true, sleepOptions());
  collect(created, destroyed);
  EXPECT_TRUE(created.contains(hidden->entityId()));
  ASSERT_TRUE(destroyed.contains(visible->entityId()));
  EXPECT_FALSE(destroyed.get(visible->entityId()));
  EXPECT_FALSE(destroyed.contains(frozen->entityId()));

  world.removeClient(clientId);
}
