#pragma once

#include "StarLua.hpp"
#include "StarGameTypes.hpp"

namespace Star {

STAR_CLASS(WorldServer);
STAR_CLASS(Object);

namespace LuaBindings {
  // sb2: F17 `powerGrid` Lua table.  With selfId = NullEntityId only the
  // world level queries exist (world script contexts); object scripts also
  // get the node functions acting on their own entity.
  LuaCallbacks makePowerGridCallbacks(WorldServer* world, EntityId selfId, Object* self = nullptr);
}
}
