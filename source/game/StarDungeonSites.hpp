#pragma once

// sb2: F68 list of the dungeons placed on a world (doc/lua/openstarbound/dungeonsites.md).
//
// A site is one dungeon id with its dungeon name, placement anchor and the
// tile bounds of everything the dungeon marked with that id.  New worlds
// record the sites when the dungeons are placed (world template dungeons,
// world.placeDungeon / tryPlaceDungeon with an id, enqueued placements with
// an id).  Worlds generated before the fork change have no record: they are
// flagged legacy and every sector that finishes loading is scanned once per
// session for real dungeon ids, growing approximate bounds; the name is a
// guess from the world template dungeon order.
//
// Stored in the world metadata as "sb2DungeonSites"
// { v: 1, legacy: bool, sites: [ ... ] }; an unknown version throws so the
// world refuses to load instead of losing the record.

#include "StarGameTypes.hpp"
#include "StarRect.hpp"
#include "StarJson.hpp"
#include "StarMaybe.hpp"
#include "StarList.hpp"
#include "StarMap.hpp"
#include "StarSet.hpp"

namespace Star {

STAR_EXCEPTION(DungeonSitesException, StarException);

struct DungeonSite {
  DungeonId dungeonId = NoDungeonId;
  // Dungeon definition name; legacy sites carry the template guess, or
  // nothing when the id is beyond the template dungeon list.
  Maybe<String> name;
  bool nameGuess = false;
  // Placement position (wrapped x), unknown for legacy sites.
  Maybe<Vec2I> anchor;
  // Inclusive tile bounds: every tile with this dungeon id has
  // x0 <= x <= x1 (after wrapping x into [x0, x0 + width)) and y0 <= y <= y1.
  // x0 is wrapped into [0, width); x1 may exceed width - 1 when the dungeon
  // crosses the world seam.
  RectI bounds = RectI::null();
  bool legacy = false;
  // "world" (world template), "script" (placeDungeon), "queued"
  // (enqueuePlacement), "legacy" (sector scan).
  String origin;
};

class DungeonSites {
public:
  static int const Version = 1;

  DungeonSites();

  // Parses the stored metadata value.  Null = world saved before F68, which
  // makes the record legacy.  Throws DungeonSitesException on unknown
  // versions or malformed entries.
  static DungeonSites fromJson(Json const& store, bool missingMeansLegacy);
  Json toJson() const;

  bool legacy() const;
  bool empty() const;

  // Records a placed dungeon from its raw (unwrapped) placement bounding
  // boxes and touched tiles.  Ids >= FirstMetaDungeonId are ignored.  A
  // second record for the same id unions the bounds and takes the newer
  // name and anchor.  Returns false when nothing was recorded.
  bool record(DungeonId dungeonId, String const& name, Vec2I const& anchor, List<RectI> const& boxes, String const& origin, int worldWidth);

  // Legacy only: extends the site of a real dungeon id seen in a loaded
  // sector with an inclusive tile rectangle (x in [0, width)).  Ids that
  // have a recorded (non legacy) site are ignored.  nameGuess is applied
  // when the site is created.
  void observe(DungeonId dungeonId, RectI const& tiles, Maybe<String> const& nameGuess, int worldWidth);

  List<DungeonSite> sites() const;
  Maybe<DungeonSite> site(DungeonId dungeonId) const;

  // Union of two inclusive tile rectangles on a wrapping x axis: the result
  // covers both with the shortest x span (x0 wrapped into [0, width)).
  static RectI extendWrapped(RectI const& bounds, RectI const& add, int worldWidth);

  // Lua / JSON shape of one site.
  static Json siteToJson(DungeonSite const& site, bool isProtected);

private:
  bool m_legacy;
  Map<DungeonId, DungeonSite> m_sites;
};

}
