#include "StarUniverseBroadcast.hpp"
#include "StarNetPackets.hpp"
#include "StarDataStreamDevices.hpp"

#include "gtest/gtest.h"

using namespace Star;

TEST(UniverseBroadcastTest, ReservedUuid) {
  EXPECT_TRUE(isUniverseBroadcastUuid(universeBroadcastUuid()));
  EXPECT_EQ(universeBroadcastUuid().hex(), String("00000000000000000000000000000000"));
  // A normal request uuid is random and never the reserved one in practice.
  EXPECT_FALSE(isUniverseBroadcastUuid(Uuid()));
  EXPECT_FALSE(isUniverseBroadcastUuid(Uuid(String("00000000000000000000000000000001"))));
}

TEST(UniverseBroadcastTest, ClientGating) {
  // Vanilla clients are legacy (version 0) and must never get the packet.
  EXPECT_FALSE(clientSupportsUniverseBroadcast(NetCompatibilityRules(LegacyVersion)));
  EXPECT_FALSE(clientSupportsUniverseBroadcast(NetCompatibilityRules(VersionNumber(1))));
  EXPECT_FALSE(clientSupportsUniverseBroadcast(NetCompatibilityRules(VersionNumber(17))));
  EXPECT_TRUE(clientSupportsUniverseBroadcast(NetCompatibilityRules(VersionNumber(18))));
  EXPECT_TRUE(clientSupportsUniverseBroadcast(NetCompatibilityRules(OpenProtocolVersion)));
  EXPECT_TRUE(clientSupportsUniverseBroadcast(NetCompatibilityRules()));
}

TEST(UniverseBroadcastTest, PacketRoundTripKeepsBroadcastMarker) {
  JsonArray args{JsonObject{{"faction", "apex"}, {"influence", 0.25}}, 42, "text"};
  UniverseMessage out(3, "sb2_factionUpdate", args, universeBroadcastUuid());

  DataStreamBuffer buffer;
  out.write(buffer);

  UniverseMessage in;
  DataStreamBuffer reader(buffer.takeData());
  in.read(reader);

  EXPECT_EQ(in.connection, 3u);
  EXPECT_EQ(in.message, String("sb2_factionUpdate"));
  EXPECT_EQ(Json(in.args), Json(args));
  EXPECT_TRUE(isUniverseBroadcastUuid(in.uuid));
  EXPECT_EQ(in.fromConnection, ServerConnectionId);

  // The JSON form used by Lua packet hooks keeps the marker too.
  UniverseMessage fromJson;
  fromJson.readJson(out.writeJson());
  EXPECT_TRUE(isUniverseBroadcastUuid(fromJson.uuid));
}

TEST(UniverseBroadcastTest, SizeValidation) {
  JsonArray small{1, 2, 3};
  EXPECT_TRUE(validateUniverseBroadcast("msg", small, DefaultUniverseBroadcastMaxBytes).isNothing());

  size_t size = universeBroadcastPayloadSize("msg", small);
  EXPECT_GT(size, 3u);
  // The limit is inclusive.
  EXPECT_TRUE(validateUniverseBroadcast("msg", small, size).isNothing());
  EXPECT_TRUE(validateUniverseBroadcast("msg", small, size - 1).isValid());

  JsonArray big{String(std::string(DefaultUniverseBroadcastMaxBytes, 'x'))};
  auto error = validateUniverseBroadcast("msg", big, DefaultUniverseBroadcastMaxBytes);
  ASSERT_TRUE(error.isValid());
  EXPECT_TRUE(error->contains("limit"));

  EXPECT_TRUE(validateUniverseBroadcast("", small, DefaultUniverseBroadcastMaxBytes).isValid());
}

TEST(UniverseBroadcastTest, QueueDropsOldestAndCounts) {
  UniverseBroadcastQueue queue(2);
  EXPECT_FALSE(queue.push("a", {}));
  EXPECT_FALSE(queue.push("b", {}));
  EXPECT_TRUE(queue.push("c", {1}));
  EXPECT_EQ(queue.size(), 2u);
  EXPECT_EQ(queue.droppedCount(), 1u);

  auto entries = queue.takeAll();
  ASSERT_EQ(entries.size(), 2u);
  EXPECT_EQ(entries[0].message, String("b"));
  EXPECT_EQ(entries[1].message, String("c"));
  EXPECT_EQ(Json(entries[1].args), Json(JsonArray{1}));
  EXPECT_EQ(queue.size(), 0u);

  queue.push("d", {});
  queue.clear();
  EXPECT_EQ(queue.size(), 0u);
  EXPECT_EQ(queue.droppedCount(), 1u);
}
