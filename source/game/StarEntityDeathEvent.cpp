#include "StarEntityDeathEvent.hpp"
#include "StarJsonExtra.hpp"

namespace Star {

Json EntityDeathEvent::toJson() const {
  JsonObject res{
    {"entityId", entityId},
    {"entityType", EntityTypeNames.getRight(entityType)},
    {"typeName", typeName},
    {"position", jsonFromVec2F(position)},
    {"worldId", worldId}
  };
  if (uniqueId)
    res["uniqueId"] = *uniqueId;
  if (killerId)
    res["killerId"] = *killerId;
  if (killerType)
    res["killerType"] = EntityTypeNames.getRight(*killerType);
  if (killerUniqueId)
    res["killerUniqueId"] = *killerUniqueId;
  if (damageSourceKind && !damageSourceKind->empty())
    res["damageSourceKind"] = *damageSourceKind;
  return res;
}

bool entityDeathReported(EntityType type) {
  return type == EntityType::Monster || type == EntityType::Npc;
}

void EntityKillTracker::record(DamageNotification const& notification) {
  EntityId source = notification.sourceEntityId;
  EntityId target = notification.targetEntityId;
  if (target == NullEntityId || source == NullEntityId || source == target)
    return;
  bool isKill = notification.hitType == HitType::Kill;
  if (!isKill && notification.healthLost <= 0.0f)
    return;

  auto& entry = m_entries[target];
  Killer killer{source, notification.damageSourceKind};
  if (isKill)
    entry.killBlow = killer;
  entry.lastAttacker = std::move(killer);
}

auto EntityKillTracker::killer(EntityId target) const -> Maybe<Killer> {
  if (auto entry = m_entries.ptr(target)) {
    if (entry->killBlow)
      return entry->killBlow;
    return entry->lastAttacker;
  }
  return {};
}

void EntityKillTracker::forget(EntityId target) {
  m_entries.remove(target);
}

size_t EntityKillTracker::size() const {
  return m_entries.size();
}

}
