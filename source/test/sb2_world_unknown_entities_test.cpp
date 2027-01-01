// sb2: F56 tests. A world sector whose entity store holds entities of a type
// the assets no longer define (their mod was uninstalled) loads with those
// entities left out, keeps every other entity, and keeps the unknown entities'
// raw JSON in the world file across any number of save/load cycles. Once the
// type is known again the entity is restored; a restored object whose space is
// taken stays kept and is retried later. Other broken entity data still fails
// to load (and is dropped) exactly as before.

#include "StarWorldServer.hpp"
#include "StarWorldStorage.hpp"
#include "StarEntityFactory.hpp"
#include "StarObject.hpp"
#include "StarObjectDatabase.hpp"
#include "StarNpc.hpp"
#include "StarNpcDatabase.hpp"
#include "StarMaterialDatabase.hpp"
#include "StarJsonExtra.hpp"
#include "StarRoot.hpp"
#include "StarFile.hpp"

#include "gtest/gtest.h"

using namespace Star;

namespace {

// Everything happens in the sector containing (100, 100): sector (3, 3).
RectI const SectorRect(96, 96, 128, 128);
Vec2I const ChairPos(100, 100);
Vec2I const SecondPos(106, 100);
Vec2I const BlockedPos(118, 100);

WorldStorage::Sector testSector() {
  return WorldStorage::Sector(3, 3);
}

bool sameStore(VersionedJson const& a, VersionedJson const& b) {
  return a.toJson() == b.toJson() && a.subVersions == b.subVersions;
}

bool containsStore(List<VersionedJson> const& list, VersionedJson const& store) {
  for (auto const& s : list) {
    if (sameStore(s, store))
      return true;
  }
  return false;
}

List<VersionedJson> chunkStore(WorldChunks const& chunks, ByteArray const& key) {
  if (auto value = chunks.maybe(key)) {
    if (*value)
      return WorldStorage::readEntitySector(**value);
  }
  return {};
}

bool hasChunk(WorldChunks const& chunks, ByteArray const& key) {
  auto value = chunks.maybe(key);
  return value && value->isValid();
}

void setChunkStore(WorldChunks& chunks, ByteArray const& key, List<VersionedJson> const& stores) {
  chunks[key] = WorldStorage::writeEntitySector(stores);
}

VersionedJson withContent(VersionedJson store, Json content) {
  store.content = std::move(content);
  return store;
}

VersionedJson objectAt(VersionedJson const& object, String const& name, Vec2I const& pos) {
  return withContent(object, object.content.set("name", name).set("tilePosition", jsonFromVec2I(pos)));
}

struct Counts {
  size_t objects = 0;
  size_t npcs = 0;
};

Counts loadAndCount(WorldServer& world) {
  world.generateRegion(SectorRect);
  Counts counts;
  for (auto const& entity : world.entityQuery(RectF(SectorRect))) {
    if (entity->entityType() == EntityType::Object)
      ++counts.objects;
    else if (entity->entityType() == EntityType::Npc)
      ++counts.npcs;
  }
  return counts;
}

struct BaseWorld {
  WorldChunks chunks;
  VersionedJson chair;
  VersionedJson npc;
};

// A generated world with a floor, a wooden chair and a persistent villager in
// the test sector, plus a dirt block where BlockedPos is.
BaseWorld makeBaseWorld() {
  auto& root = Root::singleton();
  auto materials = root.materialDatabase();
  MaterialId dirt = materials->materialId("dirt");

  WorldServer world(Vec2U(256, 256), File::ephemeralFile());
  world.generateRegion(RectI(64, 64, 160, 160));
  auto setBlock = [&](Vec2I pos) {
    ServerTile* tile = world.modifyServerTile(pos);
    EXPECT_TRUE(tile);
    tile->foreground = dirt;
    tile->background = dirt;
    tile->updateCollision(materials->materialCollisionKind(dirt));
  };
  for (int x = 90; x < 130; ++x)
    setBlock({x, 99});
  setBlock(BlockedPos);

  auto chair = root.objectDatabase()->createObject("woodenchair");
  chair->setTilePosition(ChairPos);
  world.addEntity(chair);
  EXPECT_FALSE(chair->spaces().empty());

  auto npcDatabase = root.npcDatabase();
  auto npc = npcDatabase->createNpc(npcDatabase->generateNpcVariant("human", "villager", 1.0f, 12345, JsonObject{{"persistent", true}}));
  npc->setPosition(Vec2F(112.0f, 102.0f));
  world.addEntity(npc);

  BaseWorld base;
  base.chunks = world.readChunks();
  for (auto const& store : chunkStore(base.chunks, WorldStorage::entitySectorKey(testSector()))) {
    if (store.identifier == "ObjectEntity")
      base.chair = store;
    else if (store.identifier == "NpcEntity")
      base.npc = store;
  }
  EXPECT_EQ(base.chair.identifier, "ObjectEntity");
  EXPECT_EQ(base.npc.identifier, "NpcEntity");
  return base;
}

}

TEST(Sb2WorldUnknownEntities, UnknownEntitiesAreKeptAcrossSaves) {
  auto base = makeBaseWorld();
  auto entityFactory = Root::singleton().entityFactory();

  VersionedJson unknownObject = objectAt(base.chair, "sb2_removed_mod_object", SecondPos);
  unknownObject.content = unknownObject.content.set("parameters", JsonObject{{"sb2Stock", JsonArray{"ore", 42}}});
  VersionedJson unknownNpc = withContent(base.npc,
      base.npc.content.set("npcVariant", base.npc.content.get("npcVariant").set("typeName", "sb2_removed_mod_npctype")));

  EXPECT_FALSE(entityFactory->unknownEntityType(base.chair));
  EXPECT_FALSE(entityFactory->unknownEntityType(base.npc));
  EXPECT_EQ(entityFactory->unknownEntityType(unknownObject), String("object 'sb2_removed_mod_object'"));
  EXPECT_EQ(entityFactory->unknownEntityType(unknownNpc), String("npc type 'sb2_removed_mod_npctype'"));

  auto entityKey = WorldStorage::entitySectorKey(testSector());
  auto unknownKey = WorldStorage::unknownEntitySectorKey(testSector());

  WorldChunks chunks = base.chunks;
  setChunkStore(chunks, entityKey, {base.chair, unknownObject, base.npc, unknownNpc});

  // Two full load/save cycles.
  for (int cycle = 0; cycle < 2; ++cycle) {
    WorldServer world(chunks);
    auto counts = loadAndCount(world);
    EXPECT_EQ(counts.objects, 1u) << "cycle " << cycle;
    EXPECT_EQ(counts.npcs, 1u) << "cycle " << cycle;
    chunks = world.readChunks();

    auto known = chunkStore(chunks, entityKey);
    EXPECT_EQ(known.size(), 2u) << "cycle " << cycle;
    auto kept = chunkStore(chunks, unknownKey);
    ASSERT_EQ(kept.size(), 2u) << "cycle " << cycle;
    EXPECT_TRUE(containsStore(kept, unknownObject)) << "cycle " << cycle;
    EXPECT_TRUE(containsStore(kept, unknownNpc)) << "cycle " << cycle;
  }
}

TEST(Sb2WorldUnknownEntities, RestoredWhenTheTypeIsKnownAgain) {
  auto base = makeBaseWorld();
  auto entityKey = WorldStorage::entitySectorKey(testSector());
  auto unknownKey = WorldStorage::unknownEntitySectorKey(testSector());

  // The state after the mod is reinstalled: kept entries whose types exist.
  VersionedJson secondChair = objectAt(base.chair, "woodenchair", SecondPos);
  WorldChunks chunks = base.chunks;
  setChunkStore(chunks, entityKey, {});
  setChunkStore(chunks, unknownKey, {secondChair, base.npc});

  WorldServer world(chunks);
  auto counts = loadAndCount(world);
  EXPECT_EQ(counts.objects, 1u);
  EXPECT_EQ(counts.npcs, 1u);
  chunks = world.readChunks();
  EXPECT_FALSE(hasChunk(chunks, unknownKey));
  EXPECT_EQ(chunkStore(chunks, entityKey).size(), 2u);

  // And they stay restored.
  WorldServer again(chunks);
  counts = loadAndCount(again);
  EXPECT_EQ(counts.objects, 1u);
  EXPECT_EQ(counts.npcs, 1u);
}

TEST(Sb2WorldUnknownEntities, RestoreWaitsWhileTheSpaceIsTaken) {
  auto base = makeBaseWorld();
  auto entityKey = WorldStorage::entitySectorKey(testSector());
  auto unknownKey = WorldStorage::unknownEntitySectorKey(testSector());

  // One kept chair where the live chair stands, one where a block now is.
  VersionedJson overChair = objectAt(base.chair, "woodenchair", ChairPos);
  overChair.content = overChair.content.set("parameters", JsonObject{{"sb2Marker", "overChair"}});
  VersionedJson inBlock = objectAt(base.chair, "woodenchair", BlockedPos);
  WorldChunks chunks = base.chunks;
  setChunkStore(chunks, entityKey, {base.chair});
  setChunkStore(chunks, unknownKey, {overChair, inBlock});

  EntityId liveChair = NullEntityId;
  {
    WorldServer world(chunks);
    auto counts = loadAndCount(world);
    EXPECT_EQ(counts.objects, 1u);
    for (auto const& entity : world.entityQuery(RectF(SectorRect))) {
      if (entity->entityType() == EntityType::Object)
        liveChair = entity->entityId();
    }
    chunks = world.readChunks();
    auto kept = chunkStore(chunks, unknownKey);
    ASSERT_EQ(kept.size(), 2u);
    EXPECT_TRUE(containsStore(kept, overChair));
    EXPECT_TRUE(containsStore(kept, inBlock));

    // The player takes the live chair away; the next load restores the kept
    // chair in its place, the one in the block keeps waiting.
    ASSERT_NE(liveChair, NullEntityId);
    world.removeEntity(liveChair, false);
    chunks = world.readChunks();
  }

  WorldServer world(chunks);
  auto counts = loadAndCount(world);
  EXPECT_EQ(counts.objects, 1u);
  bool restoredMarker = false;
  for (auto const& entity : world.entityQuery(RectF(SectorRect))) {
    if (auto object = as<Object>(entity))
      restoredMarker |= object->configValue("sb2Marker", "").toString() == "overChair";
  }
  EXPECT_TRUE(restoredMarker);
  chunks = world.readChunks();
  auto kept = chunkStore(chunks, unknownKey);
  ASSERT_EQ(kept.size(), 1u);
  EXPECT_TRUE(sameStore(kept[0], inBlock));
}

TEST(Sb2WorldUnknownEntities, OtherBrokenDataStillFailsAsBefore) {
  auto base = makeBaseWorld();
  auto entityFactory = Root::singleton().entityFactory();
  auto entityKey = WorldStorage::entitySectorKey(testSector());
  auto unknownKey = WorldStorage::unknownEntitySectorKey(testSector());

  VersionedJson noName = withContent(base.chair, base.chair.content.eraseKey("name"));
  VersionedJson npcNoSeed = withContent(base.npc,
      base.npc.content.set("npcVariant", base.npc.content.get("npcVariant").eraseKey("seed")));
  VersionedJson unknownKind = base.chair;
  unknownKind.identifier = "Sb2FutureEntity";

  EXPECT_FALSE(entityFactory->unknownEntityType(noName));
  EXPECT_FALSE(entityFactory->unknownEntityType(npcNoSeed));
  EXPECT_FALSE(entityFactory->unknownEntityType(unknownKind));

  WorldChunks chunks = base.chunks;
  setChunkStore(chunks, entityKey, {base.chair, noName, npcNoSeed, unknownKind});

  WorldServer world(chunks);
  auto counts = loadAndCount(world);
  EXPECT_EQ(counts.objects, 1u);
  EXPECT_EQ(counts.npcs, 0u);
  chunks = world.readChunks();
  // Dropped as before, nothing kept.
  EXPECT_FALSE(hasChunk(chunks, unknownKey));
  EXPECT_EQ(chunkStore(chunks, entityKey).size(), 1u);
}
