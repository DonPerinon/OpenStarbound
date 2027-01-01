// sb2: F64 temporary entity dormancy (docs/station-assault.md 3.7.2 in the
// sb2 mod, doc/lua/openstarbound/entitydormancy.md).
//
// The dormant set lives only in this WorldServer: nothing is written to the
// entity or to the world storage, so a dormant entity that is saved (sector
// unload, world sync, shutdown) is stored exactly like an awake one and is
// awake when it is loaded again.  Entries hold a weak reference to the entity
// they were made for; an entry whose entity left the world (removed, died,
// unloaded with its sector) is forgotten on the next tick, and an entity id
// reused by another entity never inherits dormancy.

#include "StarWorldServer.hpp"
#include "StarEntityMap.hpp"
#include "StarLogging.hpp"
#include "StarJsonExtra.hpp"

namespace Star {

double const WorldServer::DormancyMaxWakeAfter = 3600.0;

WorldServer::DormancyOptions WorldServer::parseDormancyOptions(Json const& options) {
  DormancyOptions result;
  if (options.isNull())
    return result;
  if (options.type() != Json::Type::Object)
    throw StarException(strf("sb2 F64: dormancy options must be a table, got {}", options.typeName()));

  for (auto const& pair : options.iterateObject()) {
    String const& key = pair.first;
    Json const& value = pair.second;
    if (key == "wakeAfter") {
      if (!value.canConvert(Json::Type::Float))
        throw StarException(strf("sb2 F64: wakeAfter must be a number, got {}", value.typeName()));
      double wakeAfter = value.toDouble();
      if (!(wakeAfter > 0.0))
        throw StarException(strf("sb2 F64: wakeAfter must be > 0, got {}", wakeAfter));
      result.wakeAfter = min(wakeAfter, DormancyMaxWakeAfter);
    } else if (key == "tag") {
      if (value.type() != Json::Type::String)
        throw StarException(strf("sb2 F64: tag must be a string, got {}", value.typeName()));
      result.tag = value.toString();
    } else if (key == "hidden") {
      if (value.type() != Json::Type::Bool)
        throw StarException(strf("sb2 F64: hidden must be a boolean, got {}", value.typeName()));
      result.hidden = value.toBool();
    } else {
      throw StarException(strf("sb2 F64: unknown dormancy option '{}'", key));
    }
  }
  return result;
}

WorldServer::DormancyResult WorldServer::setEntitiesDormant(List<EntityId> const& entityIds, bool dormant, DormancyOptions const& options) {
  DormancyResult result;
  HashSet<EntityId> seen;
  StringSet wokenTags;
  for (EntityId entityId : entityIds) {
    if (!seen.add(entityId))
      continue;

    auto entity = m_entityMap->entity(entityId);
    if (!entity) {
      m_dormantEntities.remove(entityId);
      result.skipped.append({entityId, "not_found"});
      continue;
    }

    if (dormant) {
      auto type = entity->entityType();
      if (type != EntityType::Npc && type != EntityType::Monster) {
        result.skipped.append({entityId, strf("kind:{}", EntityTypeNames.getRight(type))});
        continue;
      }
      if (!entity->isMaster()) {
        // Simulated by a client (e.g. a player's pet); the server cannot
        // stop its update.
        result.skipped.append({entityId, "not_master"});
        continue;
      }
      DormantEntry entry;
      entry.entity = entity;
      entry.tag = options.tag;
      entry.hidden = options.hidden;
      entry.wakeAt = m_currentTime + options.wakeAfter;
      m_dormantEntities.set(entityId, std::move(entry));
      result.ok.append(entityId);
    } else {
      if (isEntityDormant(entity))
        wokenTags.add(m_dormantEntities.get(entityId).tag);
      m_dormantEntities.remove(entityId);
      result.ok.append(entityId);
    }
  }

  if (dormant)
    Logger::info("sb2 F64: world '{}' put {} entities to sleep (tag '{}', hidden {}, wakeAfter {}s), skipped {}, dormant now {}",
        m_worldId, result.ok.size(), options.tag, options.hidden, options.wakeAfter, result.skipped.size(), m_dormantEntities.size());
  else
    Logger::info("sb2 F64: world '{}' woke {} entities (tags '{}'), skipped {}, dormant now {}",
        m_worldId, result.ok.size(), StringList::from(wokenTags).join(","), result.skipped.size(), m_dormantEntities.size());

  return result;
}

bool WorldServer::hasDormantEntities() const {
  return !m_dormantEntities.empty();
}

bool WorldServer::isEntityDormant(EntityId entityId) const {
  if (m_dormantEntities.empty())
    return false;
  if (auto entity = m_entityMap->entity(entityId))
    return isEntityDormant(entity);
  return false;
}

bool WorldServer::isEntityDormant(EntityPtr const& entity) const {
  if (!entity)
    return false;
  auto i = m_dormantEntities.find(entity->entityId());
  if (i == m_dormantEntities.end())
    return false;
  // Same control block = the very entity that was put to sleep.
  auto const& stored = i->second.entity;
  return !stored.owner_before(entity) && !entity.owner_before(stored);
}

bool WorldServer::isEntityHiddenDormant(EntityPtr const& entity) const {
  if (!isEntityDormant(entity))
    return false;
  return m_dormantEntities.get(entity->entityId()).hidden;
}

List<EntityId> WorldServer::dormantEntities(Maybe<String> const& tag) const {
  List<EntityId> result;
  for (auto const& pair : m_dormantEntities) {
    if (tag && pair.second.tag != *tag)
      continue;
    if (isEntityDormant(pair.first))
      result.append(pair.first);
  }
  result.sort();
  return result;
}

Maybe<Json> WorldServer::dormancyInfo(EntityId entityId) const {
  if (!isEntityDormant(entityId))
    return {};
  auto const& entry = m_dormantEntities.get(entityId);
  return Json(JsonObject{
      {"tag", entry.tag},
      {"hidden", entry.hidden},
      {"wakeIn", max(0.0, entry.wakeAt - m_currentTime)}
    });
}

void WorldServer::updateDormancy() {
  size_t gone = 0;
  StringMap<size_t> expired;
  auto i = m_dormantEntities.begin();
  while (i != m_dormantEntities.end()) {
    auto entity = m_entityMap->entity(i->first);
    if (!entity || !isEntityDormant(entity)) {
      ++gone;
      i = m_dormantEntities.erase(i);
    } else if (m_currentTime >= i->second.wakeAt) {
      ++expired[i->second.tag];
      i = m_dormantEntities.erase(i);
    } else {
      ++i;
    }
  }

  if (gone > 0)
    Logger::info("sb2 F64: world '{}' {} dormant entities left the world while dormant (removed or unloaded; stored awake), dormant now {}",
        m_worldId, gone, m_dormantEntities.size());
  for (auto const& pair : expired)
    Logger::warn("sb2 F64: world '{}' wakeAfter ran out, woke {} entities (tag '{}'), dormant now {}",
        m_worldId, pair.second, pair.first, m_dormantEntities.size());
}

}
