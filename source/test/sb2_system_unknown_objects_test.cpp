// sb2: F50 tests. A saved star system whose object list contains a type the
// assets no longer define (its mod was uninstalled) loads with that object
// skipped, keeps every other object, and writes the unknown object's JSON back
// unchanged. Other malformed object data still fails the load as before.

#include "StarSystemWorldServer.hpp"
#include "StarRoot.hpp"
#include "StarAssets.hpp"
#include "StarTime.hpp"
#include "StarUuid.hpp"
#include "StarJsonExtra.hpp"

#include "gtest/gtest.h"

using namespace Star;

namespace {

String knownObjectType() {
  auto types = Root::singleton().assets()->json("/system_objects.config");
  EXPECT_TRUE(types.isType(Json::Type::Object) && types.size() > 0);
  return types.iterateObject().begin()->first;
}

Json objectStore(String const& type, String const& uuid, Vec2F position) {
  return JsonObject{
    {"uuid", uuid},
    {"name", type},
    {"orbit", Json()},
    {"spawnTime", 12.5},
    {"position", jsonFromVec2F(position)},
    {"parameters", JsonObject{{"sb2Station", "player built"}}}
  };
}

Json systemStore(JsonArray objects) {
  return JsonObject{
    {"location", jsonFromVec3I(Vec3I(-892964345, 12345, -7))},
    {"objects", std::move(objects)},
    // No spawning during the test: last spawn "now", next one far away.
    {"lastSpawn", 0.0},
    {"objectSpawnTime", 1.0e9}
  };
}

ClockPtr stoppedClock() {
  return make_shared<Clock>(false);
}

}

TEST(Sb2SystemUnknownObjects, UnknownTypeIsSkippedAndPreserved) {
  String known = knownObjectType();
  String knownUuid = Uuid().hex();
  String unknownUuid = Uuid().hex();
  Json unknown = objectStore("sb2_uninstalled_mod_station", unknownUuid, Vec2F(40.0f, -8.0f))
    .set("extraModData", JsonObject{{"modules", JsonArray{"dock", "market"}}});

  SystemWorldServer system(systemStore({objectStore(known, knownUuid, Vec2F(10.0f, 20.0f)), unknown}), stoppedClock(), {});

  // The known object loaded, the unknown one is not simulated.
  ASSERT_EQ(system.objectKeys().size(), 1u);
  EXPECT_EQ(system.objectKeys()[0].hex(), knownUuid);
  EXPECT_FALSE(system.getObject(Uuid(unknownUuid)));
  ASSERT_EQ(system.unknownObjects().size(), 1u);
  EXPECT_EQ(system.unknownObjects()[0], unknown);

  // Saved back verbatim next to the known object.
  Json store = system.diskStore();
  auto objects = store.getArray("objects");
  ASSERT_EQ(objects.size(), 2u);
  bool foundKnown = false, foundUnknown = false;
  for (auto const& o : objects) {
    if (o.getString("uuid") == knownUuid)
      foundKnown = true;
    if (o == unknown)
      foundUnknown = true;
  }
  EXPECT_TRUE(foundKnown);
  EXPECT_TRUE(foundUnknown);

  // A second load/save cycle keeps it (it survives any number of saves).
  SystemWorldServer reloaded(store, stoppedClock(), {});
  EXPECT_EQ(reloaded.objectKeys().size(), 1u);
  ASSERT_EQ(reloaded.unknownObjects().size(), 1u);
  EXPECT_EQ(reloaded.unknownObjects()[0], unknown);
  EXPECT_EQ(reloaded.diskStore().getArray("objects").size(), 2u);
}

TEST(Sb2SystemUnknownObjects, OtherCorruptDataStillFails) {
  String known = knownObjectType();

  // No type name at all: not an "unknown type", still a load failure.
  Json noName = objectStore(known, Uuid().hex(), Vec2F()).eraseKey("name");
  EXPECT_ANY_THROW(SystemWorldServer(systemStore({noName}), stoppedClock(), {}));

  // Known type with a broken uuid.
  EXPECT_ANY_THROW(SystemWorldServer(systemStore({objectStore(known, "not-a-uuid", Vec2F())}), stoppedClock(), {}));

  // Known type with a broken position.
  Json badPosition = objectStore(known, Uuid().hex(), Vec2F()).set("position", "nowhere");
  EXPECT_ANY_THROW(SystemWorldServer(systemStore({badPosition}), stoppedClock(), {}));

  // An object entry that is not an object.
  EXPECT_ANY_THROW(SystemWorldServer(systemStore({Json(42)}), stoppedClock(), {}));
}
