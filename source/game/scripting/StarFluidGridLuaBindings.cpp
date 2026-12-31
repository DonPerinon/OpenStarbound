#include "StarFluidGridLuaBindings.hpp"
#include "StarFluidGrid.hpp"
#include "StarWorldServer.hpp"
#include "StarObject.hpp"
#include "StarJsonExtra.hpp"
#include "StarLuaGameConverters.hpp"

// sb2: F19 Lua API of the native fluid networks, documented in
// doc/lua/openstarbound/fluidgrid.md

namespace Star {

LuaCallbacks LuaBindings::makeFluidGridCallbacks(WorldServer* world, Object* self) {
  LuaCallbacks callbacks;

  auto grid = [world]() -> FluidGrid* {
    auto const& g = world->fluidGrid();
    return g && g->enabled() ? g.get() : nullptr;
  };
  EntityId selfId = self ? self->entityId() : NullEntityId;

  callbacks.registerCallback("available", [grid]() -> bool {
      return grid() != nullptr;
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

  callbacks.registerCallback("nodeAt", [grid](Vec2I const& tile) -> Maybe<EntityId> {
      if (auto g = grid())
        return g->nodeAt(tile);
      return {};
    });

  callbacks.registerCallback("stats", [world]() -> Json {
      if (auto const& g = world->fluidGrid())
        return g->stats();
      return Json();
    });

  callbacks.registerCallback("tierRates", [world]() -> Json {
      JsonArray rates;
      if (auto const& g = world->fluidGrid()) {
        for (auto r : g->config().tierRates)
          rates.append(r);
      }
      return rates;
    });

  if (!self)
    return callbacks;

  // The entity id is fixed in Object::init before the callbacks are made,
  // and the object pointer outlives them (removed in Object::uninit), so
  // registration also works from the script's init(), before the object is
  // in the entity map.
  callbacks.registerCallback("register", [world, self](Json const& config) -> bool {
      return world->registerFluidNode(*self, config.isNull() ? JsonObject{{"type", "port"}} : config);
    });

  callbacks.registerCallback("unregister", [world, self]() {
      world->removeFluidNode(*self);
    });

  callbacks.registerCallback("registered", [grid, selfId]() -> bool {
      auto g = grid();
      return g && g->hasNode(selfId);
    });

  callbacks.registerCallback("setConductive", [grid, selfId](bool conductive) {
      if (auto g = grid())
        g->setConductive(selfId, conductive);
    });

  callbacks.registerCallback("push", [grid, selfId](String const& fluid, double amount) -> double {
      if (auto g = grid())
        return g->push(selfId, fluid, amount);
      return 0.0;
    });

  callbacks.registerCallback("pull", [grid, selfId](double amount, Maybe<String> const& fluid) -> LuaTupleReturn<double, Maybe<String>> {
      if (auto g = grid()) {
        auto taken = g->pull(selfId, amount, fluid);
        if (taken.second > 0.0)
          return LuaTupleReturn<double, Maybe<String>>(taken.second, taken.first);
      }
      return LuaTupleReturn<double, Maybe<String>>(0.0, Maybe<String>());
    });

  callbacks.registerCallback("canPush", [grid, selfId](String const& fluid) -> LuaTupleReturn<bool, Maybe<String>> {
      if (auto g = grid()) {
        if (auto reason = g->pushRefusal(selfId, fluid))
          return LuaTupleReturn<bool, Maybe<String>>(false, *reason);
        return LuaTupleReturn<bool, Maybe<String>>(true, Maybe<String>());
      }
      return LuaTupleReturn<bool, Maybe<String>>(false, String("disabled"));
    });

  callbacks.registerCallback("lastRefusal", [grid, selfId]() -> Json {
      if (auto g = grid())
        return g->lastRefusal(selfId);
      return Json();
    });

  callbacks.registerCallback("content", [grid, selfId]() -> Json {
      if (auto g = grid()) {
        if (auto content = g->nodeContent(selfId))
          return JsonObject{{"fluid", content->first.empty() ? Json() : Json(content->first)}, {"amount", content->second}};
      }
      return Json();
    });

  callbacks.registerCallback("state", [grid, selfId]() -> Maybe<String> {
      if (auto g = grid()) {
        if (auto state = g->nodeState(selfId))
          return FluidNodeStateNames.getRight(*state);
      }
      return {};
    });

  return callbacks;
}

}
