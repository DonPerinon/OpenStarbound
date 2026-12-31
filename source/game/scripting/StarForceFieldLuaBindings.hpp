#pragma once

#include "StarLua.hpp"
#include "StarGameTypes.hpp"

namespace Star {

STAR_CLASS(WorldServer);

namespace LuaBindings {
  // sb2: F20 `forceField` Lua table.  With selfId = NullEntityId only the
  // world level queries exist (world script contexts); object scripts also
  // get create / configure / setEnabled / remove / charge for fields they own.
  LuaCallbacks makeForceFieldCallbacks(WorldServer* world, EntityId selfId);
}
}
