#pragma once

#include "StarLua.hpp"
#include "StarGameTypes.hpp"

namespace Star {

STAR_CLASS(WorldServer);
STAR_CLASS(Object);

namespace LuaBindings {
  // sb2: F19 `fluidGrid` Lua table.  With self = nullptr only the world level
  // queries exist (world script contexts); object scripts also get the node
  // functions acting on their own object.
  LuaCallbacks makeFluidGridCallbacks(WorldServer* world, Object* self);
}
}
