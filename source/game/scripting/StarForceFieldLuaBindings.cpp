#include "StarForceFieldLuaBindings.hpp"
#include "StarForceField.hpp"
#include "StarWorldServer.hpp"
#include "StarObject.hpp"
#include "StarJsonExtra.hpp"
#include "StarLuaGameConverters.hpp"

// sb2: F20 Lua API of the force fields, documented in
// doc/lua/openstarbound/forcefield.md

namespace Star {

LuaCallbacks LuaBindings::makeForceFieldCallbacks(WorldServer* world, EntityId selfId) {
  LuaCallbacks callbacks;

  auto manager = [world]() -> FieldManager* {
    auto const& m = world->fieldManager();
    return m && m->enabled() ? m.get() : nullptr;
  };

  callbacks.registerCallback("available", [manager]() -> bool {
      return manager() != nullptr;
    });

  callbacks.registerCallback("status", [world](FieldId id) -> Json {
      if (auto const& m = world->fieldManager())
        return m->status(id);
      return Json();
    });

  callbacks.registerCallback("list", [world]() -> Json {
      if (auto const& m = world->fieldManager())
        return m->list();
      return JsonArray();
    });

  callbacks.registerCallback("fieldsAt", [world](Vec2F const& position) -> Json {
      if (auto const& m = world->fieldManager())
        return m->fieldsAt(position);
      return JsonArray();
    });

  callbacks.registerCallback("stats", [world]() -> Json {
      if (auto const& m = world->fieldManager())
        return m->stats();
      return Json();
    });

  if (selfId == NullEntityId)
    return callbacks;

  auto ownField = [manager, selfId](FieldId id) -> FieldManager* {
    auto m = manager();
    if (m && m->owner(id) == selfId)
      return m;
    return nullptr;
  };

  auto origin = [world, selfId]() -> Vec2F {
    if (auto object = world->get<Object>(selfId))
      return object->position();
    return Vec2F();
  };

  // Returns the field id, or nil and the reason (disabled, limit, overlap).
  // Malformed settings raise a Lua error.
  callbacks.registerCallback("create", [world, manager, origin, selfId](Json const& settings) -> LuaTupleReturn<Maybe<FieldId>, Maybe<String>> {
      typedef LuaTupleReturn<Maybe<FieldId>, Maybe<String>> Ret;
      auto m = manager();
      if (!m)
        return Ret(Maybe<FieldId>(), String("force fields are disabled (sb2_fields.config enabled=false)"));
      auto result = m->create(selfId, FieldSettings::fromJson(settings, origin()), world->fieldTime());
      if (result.id == NullFieldId)
        return Ret(Maybe<FieldId>(), result.error);
      return Ret(result.id, Maybe<String>());
    });

  callbacks.registerCallback("configure", [world, ownField, origin](FieldId id, Json const& settings) -> LuaTupleReturn<bool, Maybe<String>> {
      typedef LuaTupleReturn<bool, Maybe<String>> Ret;
      auto m = ownField(id);
      if (!m)
        return Ret(false, String("not a field of this object"));
      auto error = m->configure(id, FieldSettings::fromJson(settings, origin(), *m->settings(id)), world->fieldTime());
      if (!error.empty())
        return Ret(false, error);
      return Ret(true, Maybe<String>());
    });

  callbacks.registerCallback("setEnabled", [world, ownField](FieldId id, bool enabled) -> bool {
      if (auto m = ownField(id))
        return m->setEnabled(id, enabled, world->fieldTime());
      return false;
    });

  callbacks.registerCallback("remove", [ownField](FieldId id) -> bool {
      if (auto m = ownField(id))
        return m->remove(id);
      return false;
    });

  callbacks.registerCallback("charge", [ownField](FieldId id, double joules) -> bool {
      if (auto m = ownField(id))
        return m->charge(id, joules);
      return false;
    });

  callbacks.registerCallback("setCharge", [ownField](FieldId id, double joules) -> bool {
      if (auto m = ownField(id))
        return m->setCharge(id, joules);
      return false;
    });

  callbacks.registerCallback("owned", [manager, selfId]() -> List<FieldId> {
      if (auto m = manager())
        return m->fieldsOwnedBy(selfId);
      return {};
    });

  return callbacks;
}

}
