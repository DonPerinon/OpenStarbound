#include "StarDungeonSites.hpp"
#include "StarJsonExtra.hpp"
#include "StarMathCommon.hpp"

namespace Star {

namespace {
  // Normalises raw inclusive x bounds: x0 wrapped into [0, width), x1 keeps
  // the span; a span covering the whole world becomes [0, width - 1].
  RectI normaliseX(RectI rect, int worldWidth) {
    if (worldWidth <= 0)
      return rect;
    int span = rect.xMax() - rect.xMin();
    if (span >= worldWidth - 1)
      return RectI(0, rect.yMin(), worldWidth - 1, rect.yMax());
    int x0 = pmod(rect.xMin(), worldWidth);
    return RectI(x0, rect.yMin(), x0 + span, rect.yMax());
  }

  Json boundsToJson(RectI const& rect) {
    return JsonArray{rect.xMin(), rect.yMin(), rect.xMax(), rect.yMax()};
  }

  RectI boundsFromJson(Json const& v) {
    if (v.type() != Json::Type::Array || v.size() != 4)
      throw DungeonSitesException("bounds must be [x0, y0, x1, y1]");
    RectI rect(v.getInt(0), v.getInt(1), v.getInt(2), v.getInt(3));
    if (rect.xMin() > rect.xMax() || rect.yMin() > rect.yMax())
      throw DungeonSitesException(strf("bounds {} are inverted", v));
    return rect;
  }
}

DungeonSites::DungeonSites() : m_legacy(false) {}

DungeonSites DungeonSites::fromJson(Json const& store, bool missingMeansLegacy) {
  DungeonSites result;
  if (store.isNull()) {
    result.m_legacy = missingMeansLegacy;
    return result;
  }
  try {
    int version = store.getInt("v");
    if (version != Version)
      throw DungeonSitesException(strf("unknown sb2DungeonSites version {} (this build knows {})", version, Version));
    result.m_legacy = store.getBool("legacy", false);
    for (auto const& entry : store.getArray("sites", {})) {
      DungeonSite site;
      int64_t id = entry.getInt("dungeonId");
      if (id < 0 || id >= FirstMetaDungeonId)
        throw DungeonSitesException(strf("dungeonId {} is not a real dungeon id", id));
      site.dungeonId = (DungeonId)id;
      site.name = entry.optString("name");
      site.nameGuess = entry.getBool("nameGuess", false);
      if (auto anchor = entry.opt("anchor"))
        site.anchor = jsonToVec2I(*anchor);
      site.bounds = boundsFromJson(entry.get("bounds"));
      site.legacy = entry.getBool("legacy", false);
      site.origin = entry.getString("origin", site.legacy ? "legacy" : "world");
      if (result.m_sites.contains(site.dungeonId))
        throw DungeonSitesException(strf("dungeonId {} listed twice", site.dungeonId));
      result.m_sites[site.dungeonId] = std::move(site);
    }
  } catch (DungeonSitesException const&) {
    throw;
  } catch (std::exception const& e) {
    throw DungeonSitesException("malformed sb2DungeonSites", e);
  }
  return result;
}

Json DungeonSites::toJson() const {
  JsonArray sites;
  for (auto const& pair : m_sites) {
    auto const& site = pair.second;
    JsonObject entry{
      {"dungeonId", site.dungeonId},
      {"bounds", boundsToJson(site.bounds)},
      {"origin", site.origin}
    };
    if (site.name)
      entry["name"] = *site.name;
    if (site.nameGuess)
      entry["nameGuess"] = true;
    if (site.anchor)
      entry["anchor"] = jsonFromVec2I(*site.anchor);
    if (site.legacy)
      entry["legacy"] = true;
    sites.append(std::move(entry));
  }
  return JsonObject{
    {"v", Version},
    {"legacy", m_legacy},
    {"sites", std::move(sites)}
  };
}

bool DungeonSites::legacy() const {
  return m_legacy;
}

bool DungeonSites::empty() const {
  return m_sites.empty();
}

bool DungeonSites::record(DungeonId dungeonId, String const& name, Vec2I const& anchor, List<RectI> const& boxes, String const& origin, int worldWidth) {
  if (!isRealDungeon(dungeonId))
    return false;
  RectI raw = RectI::null();
  for (auto const& box : boxes) {
    if (box.xMin() > box.xMax() || box.yMin() > box.yMax())
      continue;
    if (raw.isNull())
      raw = box;
    else
      raw.combine(box);
  }
  if (raw.isNull())
    return false;
  RectI bounds = normaliseX(raw, worldWidth);
  Vec2I wrappedAnchor = anchor;
  if (worldWidth > 0)
    wrappedAnchor[0] = pmod(anchor[0], worldWidth);

  auto it = m_sites.find(dungeonId);
  if (it != m_sites.end() && !it->second.legacy) {
    auto& site = it->second;
    site.bounds = extendWrapped(site.bounds, bounds, worldWidth);
    site.name = name;
    site.nameGuess = false;
    site.anchor = wrappedAnchor;
    site.origin = origin;
  } else {
    DungeonSite site;
    site.dungeonId = dungeonId;
    site.name = name;
    site.anchor = wrappedAnchor;
    site.bounds = bounds;
    site.origin = origin;
    m_sites[dungeonId] = std::move(site);
  }
  return true;
}

void DungeonSites::observe(DungeonId dungeonId, RectI const& tiles, Maybe<String> const& nameGuess, int worldWidth) {
  if (!m_legacy || !isRealDungeon(dungeonId))
    return;
  auto it = m_sites.find(dungeonId);
  if (it == m_sites.end()) {
    DungeonSite site;
    site.dungeonId = dungeonId;
    site.name = nameGuess;
    site.nameGuess = nameGuess.isValid();
    site.bounds = normaliseX(tiles, worldWidth);
    site.legacy = true;
    site.origin = "legacy";
    m_sites[dungeonId] = std::move(site);
  } else if (it->second.legacy) {
    it->second.bounds = extendWrapped(it->second.bounds, tiles, worldWidth);
  }
}

List<DungeonSite> DungeonSites::sites() const {
  return m_sites.values();
}

Maybe<DungeonSite> DungeonSites::site(DungeonId dungeonId) const {
  return m_sites.maybe(dungeonId);
}

RectI DungeonSites::extendWrapped(RectI const& bounds, RectI const& add, int worldWidth) {
  if (bounds.isNull())
    return normaliseX(add, worldWidth);
  int y0 = std::min(bounds.yMin(), add.yMin());
  int y1 = std::max(bounds.yMax(), add.yMax());
  if (worldWidth <= 0)
    return RectI(std::min(bounds.xMin(), add.xMin()), y0, std::max(bounds.xMax(), add.xMax()), y1);

  // Circular union of two inclusive ranges: try every rotation that keeps
  // one range start as the union start and take the shortest cover.
  int aStart = pmod(bounds.xMin(), worldWidth);
  int aLen = bounds.xMax() - bounds.xMin() + 1;
  int bStart = pmod(add.xMin(), worldWidth);
  int bLen = add.xMax() - add.xMin() + 1;
  if (aLen >= worldWidth || bLen >= worldWidth)
    return RectI(0, y0, worldWidth - 1, y1);

  auto coverFrom = [&](int start) -> int {
    int aEnd = pmod(aStart - start, worldWidth) + aLen;
    int bEnd = pmod(bStart - start, worldWidth) + bLen;
    return std::max(aEnd, bEnd);
  };
  int fromA = coverFrom(aStart);
  int fromB = coverFrom(bStart);
  int start = fromA <= fromB ? aStart : bStart;
  int len = std::min(fromA, fromB);
  if (len >= worldWidth)
    return RectI(0, y0, worldWidth - 1, y1);
  return RectI(start, y0, start + len - 1, y1);
}

Json DungeonSites::siteToJson(DungeonSite const& site, bool isProtected) {
  JsonObject result{
    {"dungeonId", site.dungeonId},
    {"bounds", boundsToJson(site.bounds)},
    {"protected", isProtected},
    {"source", site.legacy ? "legacy" : "recorded"},
    {"origin", site.origin},
    {"legacy", site.legacy},
    {"nameGuess", site.nameGuess},
    {"complete", !site.legacy}
  };
  if (site.name)
    result["name"] = *site.name;
  if (site.anchor)
    result["anchor"] = jsonFromVec2I(*site.anchor);
  return result;
}

}
