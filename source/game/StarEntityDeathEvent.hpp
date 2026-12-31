#pragma once

#include "StarJson.hpp"
#include "StarVector.hpp"
#include "StarDamage.hpp"
#include "StarEntity.hpp"

namespace Star {

// sb2 fork (F12): data for the world script hook entityDeath(event).
// Built by WorldServer when a monster or NPC is removed because it died.
struct EntityDeathEvent {
  EntityId entityId = NullEntityId;
  EntityType entityType = EntityType::Monster;
  // Monster type (monster->typeName()) or NPC type (npc->npcType()).
  String typeName;
  Maybe<String> uniqueId;
  Vec2F position;
  String worldId;

  // Entity that dealt the killing blow, or failing that the last entity that
  // damaged the target. Projectiles report their owner, as in DamageSource.
  Maybe<EntityId> killerId;
  Maybe<EntityType> killerType;
  // For players this is the player uuid.
  Maybe<String> killerUniqueId;
  Maybe<String> damageSourceKind;

  // Keys: entityId, entityType ("monster"/"npc"), typeName, uniqueId,
  // position [x, y], worldId, killerId, killerType, killerUniqueId,
  // damageSourceKind. Unknown values are left out (nil in Lua).
  Json toJson() const;
};

// Only monsters and NPCs produce entityDeath events.
bool entityDeathReported(EntityType type);

// Remembers who hit monsters/NPCs so the killer is known when they die.
// One small entry per damaged entity, dropped with forget() on removal.
class EntityKillTracker {
public:
  struct Killer {
    EntityId entityId;
    String damageSourceKind;
  };

  // Feed every damage notification whose target is a monster or NPC.
  void record(DamageNotification const& notification);
  // Kill-blow source if known, otherwise the last attacker; self damage and
  // NullEntityId sources never count as a killer.
  Maybe<Killer> killer(EntityId target) const;
  void forget(EntityId target);
  size_t size() const;

private:
  struct Entry {
    Maybe<Killer> killBlow;
    Maybe<Killer> lastAttacker;
  };
  HashMap<EntityId, Entry> m_entries;
};

}
