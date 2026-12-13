#include "StarUniverseBroadcast.hpp"
#include "StarDataStreamDevices.hpp"
#include "StarDataStreamExtra.hpp"
#include "StarJsonExtra.hpp"

namespace Star {

Uuid const& universeBroadcastUuid() {
  static Uuid const uuid(ByteArray(UuidSize, 0));
  return uuid;
}

bool isUniverseBroadcastUuid(Uuid const& uuid) {
  return uuid == universeBroadcastUuid();
}

bool clientSupportsUniverseBroadcast(NetCompatibilityRules const& rules) {
  return !rules.isLegacy() && rules.version() >= UniverseMessageMinProtocolVersion;
}

size_t universeBroadcastPayloadSize(String const& message, JsonArray const& args) {
  DataStreamBuffer ds;
  ds.write(message);
  ds.write(args);
  return ds.size();
}

Maybe<String> validateUniverseBroadcast(String const& message, JsonArray const& args, size_t maxBytes) {
  if (message.empty())
    return String("message name is empty");
  size_t size = universeBroadcastPayloadSize(message, args);
  if (size > maxBytes)
    return String(strf("message '{}' is {} bytes, limit is {} bytes", message, size, maxBytes));
  return {};
}

UniverseBroadcastQueue::UniverseBroadcastQueue(size_t capacity)
  : m_capacity(max<size_t>(capacity, 1)), m_dropped(0) {}

bool UniverseBroadcastQueue::push(String message, JsonArray args) {
  bool dropped = false;
  while (m_entries.size() >= m_capacity) {
    m_entries.takeFirst();
    ++m_dropped;
    dropped = true;
  }
  m_entries.append(Entry{std::move(message), std::move(args)});
  return dropped;
}

List<UniverseBroadcastQueue::Entry> UniverseBroadcastQueue::takeAll() {
  List<Entry> result;
  while (!m_entries.empty())
    result.append(m_entries.takeFirst());
  return result;
}

size_t UniverseBroadcastQueue::size() const {
  return m_entries.size();
}

size_t UniverseBroadcastQueue::capacity() const {
  return m_capacity;
}

size_t UniverseBroadcastQueue::droppedCount() const {
  return m_dropped;
}

void UniverseBroadcastQueue::clear() {
  m_entries.clear();
}

}
