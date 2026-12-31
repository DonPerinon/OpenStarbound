#include "StarPowerGridLuaBindings.hpp"
#include "StarPowerGrid.hpp"
#include "StarWorldServer.hpp"
#include "StarJsonExtra.hpp"
#include "StarLuaGameConverters.hpp"

// sb2: F17 Lua API of the native power grid, documented in
// doc/lua/openstarbound/powergrid.md

namespace Star {

LuaCallbacks LuaBindings::makePowerGridCallbacks(WorldServer* world, EntityId selfId, Object* self) {
  LuaCallbacks callbacks;

  auto grid = [world]() -> PowerGrid* {
    auto const& g = world->powerGrid();
    return g && g->enabled() ? g.get() : nullptr;
  };

  callbacks.registerCallback("available", [grid]() -> bool {
      return grid() != nullptr;
    });

  callbacks.registerCallback("classes", [world]() -> Json {
      if (auto const& g = world->powerGrid())
        return jsonFromStringList(g->config().classes);
      return JsonArray();
    });

  callbacks.registerCallback("networkInfo", [grid, selfId](Maybe<EntityId> entityId) -> Json {
      if (auto g = grid())
        return g->networkInfo(entityId.value(selfId));
      return Json();
    });

  callbacks.registerCallback("networks", [grid]() -> Json {
      if (auto g = grid())
        return g->networks();
      return JsonArray();
    });

  callbacks.registerCallback("stats", [world]() -> Json {
      if (auto const& g = world->powerGrid())
        return g->stats();
      return Json();
    });

  callbacks.registerCallback("setClass", [world, selfId](Maybe<EntityId> entityId, String const& className, Maybe<int> order) -> bool {
      return world->setPowerNodeClass(entityId.value(selfId), className, order.value(0));
    });

  callbacks.registerCallback("nodeClass", [grid, selfId](Maybe<EntityId> entityId) -> Json {
      if (auto g = grid()) {
        if (auto cls = g->nodeClass(entityId.value(selfId)))
          return JsonObject{{"class", cls->first}, {"order", cls->second}};
      }
      return Json();
    });

  callbacks.registerCallback("fuelConsumed", [grid](Maybe<bool> reset) -> Json {
      JsonObject result;
      if (auto g = grid()) {
        for (auto const& p : g->fuelConsumed(reset.value(false)))
          result[p.first] = p.second;
      }
      return result;
    });

  if (selfId == NullEntityId)
    return callbacks;

  // sb2: objects call register from init(), before they are in the entity
  // map, so the object pointer is passed along instead of looked up by id.
  callbacks.registerCallback("register", [world, selfId, self](Json const& config) -> bool {
      return world->registerPowerNode(selfId, config.isNull() ? JsonObject() : config, self);
    });

  callbacks.registerCallback("unregister", [grid, selfId]() {
      if (auto g = grid())
        g->removeNode(selfId);
    });

  callbacks.registerCallback("registered", [grid, selfId]() -> bool {
      auto g = grid();
      return g && g->hasNode(selfId);
    });

  callbacks.registerCallback("setConductive", [grid, selfId](bool conductive) {
      if (auto g = grid())
        g->setConductive(selfId, conductive);
    });

  callbacks.registerCallback("setSupply", [grid, selfId](double watts) {
      if (auto g = grid())
        g->setSupply(selfId, watts);
    });

  callbacks.registerCallback("request", [grid, selfId](double joules) -> bool {
      if (auto g = grid())
        return g->request(selfId, joules);
      return false;
    });

  callbacks.registerCallback("energy", [grid, selfId](Maybe<bool> excludeBatteries) -> double {
      if (auto g = grid())
        return g->energy(selfId, excludeBatteries.value(false));
      return 0.0;
    });

  callbacks.registerCallback("nodeEnergy", [grid, selfId]() -> double {
      if (auto g = grid())
        return g->nodeEnergy(selfId);
      return 0.0;
    });

  callbacks.registerCallback("powered", [grid, selfId]() -> bool {
      auto g = grid();
      return g && g->isPowered(selfId);
    });

  callbacks.registerCallback("networkState", [grid, selfId]() -> Maybe<String> {
      if (auto g = grid()) {
        if (auto state = g->networkState(selfId))
          return PowerNetworkStateNames.getRight(*state);
      }
      return {};
    });

  callbacks.registerCallback("batteryStored", [grid, selfId]() -> Maybe<double> {
      if (auto g = grid())
        return g->batteryStored(selfId);
      return {};
    });

  callbacks.registerCallback("setBatteryStored", [grid, selfId](double joules) {
      if (auto g = grid())
        g->setBatteryStored(selfId, joules);
    });

  callbacks.registerCallback("setBatteryCapacity", [grid, selfId](double joules) {
      if (auto g = grid())
        g->setBatteryCapacity(selfId, joules);
    });

  callbacks.registerCallback("addBatteryEnergy", [grid, selfId](double joules) {
      if (auto g = grid())
        g->addBatteryEnergy(selfId, joules);
    });

  return callbacks;
}

}
