#pragma once

#include "StarJson.hpp"
#include "StarUuid.hpp"
#include "StarNetCompatibility.hpp"

namespace Star {

// Fire-and-forget server -> client universe messages ("universe broadcasts").
//
// A broadcast reuses the existing UniverseMessage packet; the reserved all-zero
// uuid marks it as fire-and-forget, so receivers never answer it. No packet
// layout changes, so the network protocol version stays the same.

// First OpenProtocolVersion that understands the UniverseMessage packet. Legacy
// (vanilla) clients report version 0 and never receive one.
VersionNumber const UniverseMessageMinProtocolVersion = 18;

// Default cap on the serialized size of message name + args, overridable with
// "broadcastMaxBytes" in /universe_server.config.
size_t const DefaultUniverseBroadcastMaxBytes = 64 * 1024;

// Pending broadcasts a client keeps while its player is not in a world.
size_t const UniverseBroadcastQueueCapacity = 256;

// The reserved uuid (all zero bytes) that marks a UniverseMessage as a broadcast.
Uuid const& universeBroadcastUuid();
bool isUniverseBroadcastUuid(Uuid const& uuid);

// True if a client with these rules may be sent a UniverseMessage packet.
bool clientSupportsUniverseBroadcast(NetCompatibilityRules const& rules);

// Serialized size in bytes of the message name and args as they go on the wire.
size_t universeBroadcastPayloadSize(String const& message, JsonArray const& args);

// Returns an error description if the broadcast must be rejected, otherwise none.
Maybe<String> validateUniverseBroadcast(String const& message, JsonArray const& args, size_t maxBytes);

// Bounded FIFO of broadcasts waiting for delivery to the main player. When full,
// the oldest entry is dropped and counted; the owner logs the drop.
class UniverseBroadcastQueue {
public:
  struct Entry {
    String message;
    JsonArray args;
  };

  explicit UniverseBroadcastQueue(size_t capacity = UniverseBroadcastQueueCapacity);

  // Returns true if an older entry had to be dropped to make room.
  bool push(String message, JsonArray args);
  List<Entry> takeAll();
  size_t size() const;
  size_t capacity() const;
  size_t droppedCount() const;
  void clear();

private:
  size_t m_capacity;
  size_t m_dropped;
  Deque<Entry> m_entries;
};

}
