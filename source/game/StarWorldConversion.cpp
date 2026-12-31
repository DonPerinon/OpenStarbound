#include "StarWorldConversion.hpp"
#include "StarJsonExtra.hpp"
#include "StarEncode.hpp"
#include "StarRoot.hpp"
#include "StarMaterialDatabase.hpp"
#include "StarLiquidsDatabase.hpp"

namespace Star {

EnumMap<WorldConversionStatus> const WorldConversionStatusNames{
  {WorldConversionStatus::Active, "active"},
  {WorldConversionStatus::Complete, "complete"},
  {WorldConversionStatus::Error, "error"}
};

namespace {
  String const NoneName = "none";
  StringList const SkipNames = {"construction", "protected", "modified", "dungeons"};
  StringList const DefaultSkip = {"construction", "protected", "modified"};
  size_t const MaxIdLength = 64;

  // An empty Lua table arrives as an empty array.
  JsonObject mappingObject(Json const& spec, String const& key) {
    auto value = spec.get(key, Json());
    if (value.isNull())
      return {};
    if (value.isType(Json::Type::Array) && value.size() == 0)
      return {};
    if (!value.isType(Json::Type::Object))
      throw WorldConversionException::format("'{}' must be a table of from = to", key);
    return value.toObject();
  }

  String nameOf(Json const& value, String const& what) {
    if (!value.isType(Json::Type::String))
      throw WorldConversionException::format("{} must be a name, got {}", what, value.repr());
    return value.toString();
  }

  LiquidId liquidFor(String const& name, bool allowNone) {
    if (allowNone && name == NoneName)
      return EmptyLiquidId;
    auto liquids = Root::singleton().liquidsDatabase();
    if (!liquids->isLiquidName(name))
      throw WorldConversionException::format("unknown liquid '{}'", name);
    auto id = liquids->liquidId(name);
    if (id == EmptyLiquidId)
      throw WorldConversionException::format("liquid '{}' is not a real liquid", name);
    return id;
  }

  MaterialId materialFor(String const& name, bool allowNone) {
    if (allowNone && name == NoneName)
      return EmptyMaterialId;
    auto materials = Root::singleton().materialDatabase();
    if (!materials->isMaterialName(name))
      throw WorldConversionException::format("unknown material '{}'", name);
    auto id = materials->materialId(name);
    if (!isRealMaterial(id))
      throw WorldConversionException::format("material '{}' is not a real material", name);
    return id;
  }

  ModId modFor(String const& name, bool allowNone) {
    if (allowNone && name == NoneName)
      return NoModId;
    auto materials = Root::singleton().materialDatabase();
    if (!materials->isModName(name))
      throw WorldConversionException::format("unknown mod '{}'", name);
    auto id = materials->modId(name);
    if (!isRealMod(id))
      throw WorldConversionException::format("mod '{}' is not a real mod", name);
    return id;
  }

  Json normalizeArea(Json const& area) {
    if (area.isType(Json::Type::String)) {
      auto kind = area.toString();
      if (kind != "world" && kind != "surface")
        throw WorldConversionException::format("area must be \"world\", \"surface\" or {{x1, y1, x2, y2}}, got '{}'", kind);
      return kind;
    }
    if (area.isType(Json::Type::Array) && area.size() == 4) {
      JsonArray rect;
      for (auto const& v : area.iterateArray()) {
        if (!v.canConvert(Json::Type::Int))
          throw WorldConversionException("area rect must be four numbers {x1, y1, x2, y2}");
        rect.append(v.toInt());
      }
      if (rect[0].toInt() >= rect[2].toInt() || rect[1].toInt() >= rect[3].toInt())
        throw WorldConversionException("area rect must have x1 < x2 and y1 < y2");
      return rect;
    }
    throw WorldConversionException("area must be \"world\", \"surface\" or {x1, y1, x2, y2}");
  }

  // Validated, normalized copy of a spec from Lua.
  Json normalizeSpec(Json const& spec) {
    if (!spec.isType(Json::Type::Object))
      throw WorldConversionException("conversion spec must be a table");
    for (auto const& key : spec.toObject().keys()) {
      if (!StringList{"id", "area", "liquids", "materials", "mods", "skip", "protect"}.contains(key))
        throw WorldConversionException::format("unknown conversion field '{}'", key);
    }

    JsonObject result;
    auto id = spec.get("id", Json());
    if (!id.isType(Json::Type::String) || id.toString().empty() || id.toString().size() > MaxIdLength)
      throw WorldConversionException::format("id must be a non empty string of at most {} bytes", MaxIdLength);
    result["id"] = id;
    result["area"] = normalizeArea(spec.get("area", "world"));

    result["liquids"] = mappingObject(spec, "liquids");
    result["materials"] = mappingObject(spec, "materials");
    result["mods"] = mappingObject(spec, "mods");

    StringList skip = DefaultSkip;
    if (auto skipJson = spec.opt("skip")) {
      if (!skipJson->isType(Json::Type::Array))
        throw WorldConversionException("skip must be a list of names");
      skip = {"construction", "protected"};
      for (auto const& v : skipJson->iterateArray()) {
        auto name = nameOf(v, "skip entry");
        if (!SkipNames.contains(name))
          throw WorldConversionException::format("unknown skip '{}' (known: {})", name, SkipNames.join(", "));
        if (!skip.contains(name))
          skip.append(name);
      }
    }
    result["skip"] = jsonFromStringList(skip);

    JsonArray protect;
    if (auto protectJson = spec.opt("protect")) {
      if (!protectJson->isType(Json::Type::Array))
        throw WorldConversionException("protect must be a list of {center = {x, y}, radius = r}");
      for (auto const& circle : protectJson->iterateArray()) {
        if (!circle.isType(Json::Type::Object))
          throw WorldConversionException("protect entry must be {center = {x, y}, radius = r}");
        Vec2F center;
        float radius;
        try {
          center = jsonToVec2F(circle.get("center"));
          radius = circle.getFloat("radius");
        } catch (std::exception const&) {
          throw WorldConversionException("protect entry must be {center = {x, y}, radius = r}");
        }
        if (!(radius > 0.0f) || radius > 100000.0f)
          throw WorldConversionException::format("protect radius must be in (0, 100000], got {}", radius);
        protect.append(JsonObject{{"center", jsonFromVec2F(center)}, {"radius", radius}});
      }
    }
    result["protect"] = protect;
    return result;
  }

  Vec2S sectorGrid(Vec2U const& worldSize) {
    return Vec2S((worldSize[0] + WorldSectorSize - 1) / WorldSectorSize, (worldSize[1] + WorldSectorSize - 1) / WorldSectorSize);
  }

}

WorldConversionConfig WorldConversionConfig::fromJson(Json const& json) {
  WorldConversionConfig config;
  if (json.isNull())
    return config;
  if (!json.isType(Json::Type::Object))
    throw WorldConversionException("sb2_world_conversion.config must be an object");

  auto version = json.getInt("schema_version", 1);
  if (version != 1)
    throw WorldConversionException::format("sb2_world_conversion.config: unknown schema_version {}", version);

  config.enabled = json.getBool("enabled", config.enabled);
  auto tiles = json.getInt("tiles_per_tick", config.tilesPerTick);
  if (tiles < 1 || tiles > 1 << 20)
    throw WorldConversionException::format("sb2_world_conversion.config: tiles_per_tick must be in [1, 1048576], got {}", tiles);
  config.tilesPerTick = (unsigned)tiles;
  config.msPerTick = json.getDouble("ms_per_tick", config.msPerTick);
  if (!(config.msPerTick > 0.0) || config.msPerTick > 100.0)
    throw WorldConversionException::format("sb2_world_conversion.config: ms_per_tick must be in (0, 100], got {}", config.msPerTick);
  auto maxJobs = json.getInt("max_jobs", (int64_t)config.maxJobs);
  if (maxJobs < 1 || maxJobs > 256)
    throw WorldConversionException::format("sb2_world_conversion.config: max_jobs must be in [1, 256], got {}", maxJobs);
  config.maxJobs = (size_t)maxJobs;
  auto maxProtect = json.getInt("max_protect", (int64_t)config.maxProtect);
  if (maxProtect < 0 || maxProtect > 1024)
    throw WorldConversionException::format("sb2_world_conversion.config: max_protect must be in [0, 1024], got {}", maxProtect);
  config.maxProtect = (size_t)maxProtect;
  config.reapplyBiomeFilter = json.getBool("reapply_biome_filter", config.reapplyBiomeFilter);
  return config;
}

WorldConversionJob WorldConversionJob::create(Json const& spec, uint64_t seq, Vec2U const& worldSize, int surfaceMinY, size_t maxProtect) {
  WorldConversionJob job;
  job.spec = normalizeSpec(spec);
  job.id = job.spec.getString("id");
  job.seq = seq;
  job.compile(worldSize, surfaceMinY, maxProtect);
  job.done = ByteArray((job.grid[0] * job.grid[1] + 7) / 8, 0);
  return job;
}

void WorldConversionJob::compile(Vec2U const& worldSize, int surfaceMinY, size_t maxProtect) {
  rules = WorldConversionRules();
  rects.clear();
  grid = sectorGrid(worldSize);

  for (auto const& pair : spec.getObject("liquids")) {
    auto from = liquidFor(pair.first, false);
    rules.liquids[from] = liquidFor(nameOf(pair.second, strf("liquids.{}", pair.first)), true);
  }
  for (auto const& pair : spec.getObject("materials")) {
    auto from = materialFor(pair.first, false);
    WorldConversionMaterialTarget target;
    if (pair.second.isType(Json::Type::Object)) {
      for (auto const& key : pair.second.toObject().keys()) {
        if (key != "liquid" && key != "background")
          throw WorldConversionException::format("materials.{}: unknown field '{}' (liquid, background)", pair.first, key);
      }
      target.liquid = liquidFor(nameOf(pair.second.get("liquid", Json()), strf("materials.{}.liquid", pair.first)), false);
      if (auto background = pair.second.opt("background"))
        target.background = materialFor(nameOf(*background, strf("materials.{}.background", pair.first)), true);
    } else {
      target.material = materialFor(nameOf(pair.second, strf("materials.{}", pair.first)), true);
    }
    rules.materials[from] = target;
  }
  for (auto const& pair : spec.getObject("mods")) {
    auto from = modFor(pair.first, false);
    rules.mods[from] = modFor(nameOf(pair.second, strf("mods.{}", pair.first)), true);
  }
  if (rules.liquids.empty() && rules.materials.empty() && rules.mods.empty())
    throw WorldConversionException("conversion has nothing to convert (liquids, materials and mods are empty)");

  // No chains: every mapping is applied once to the original value, so a
  // target that is also a source would make a re-run change the result.
  for (auto const& pair : rules.liquids) {
    if (pair.second != EmptyLiquidId && rules.liquids.contains(pair.second))
      throw WorldConversionException("liquids: a target liquid is also converted (chains are not allowed)");
  }
  for (auto const& pair : rules.materials) {
    if (pair.second.material != EmptyMaterialId && rules.materials.contains(pair.second.material))
      throw WorldConversionException("materials: a target material is also converted (chains are not allowed)");
    if (pair.second.liquid != EmptyLiquidId && rules.liquids.contains(pair.second.liquid))
      throw WorldConversionException("materials: a target liquid is also converted by liquids (chains are not allowed)");
    if (pair.second.background && *pair.second.background != EmptyMaterialId && rules.materials.contains(*pair.second.background))
      throw WorldConversionException("materials: a background target is also converted (chains are not allowed)");
  }
  for (auto const& pair : rules.mods) {
    if (pair.second != NoModId && rules.mods.contains(pair.second))
      throw WorldConversionException("mods: a target mod is also converted (chains are not allowed)");
  }

  auto skip = jsonToStringList(spec.get("skip"));
  rules.skipModified = skip.contains("modified");
  rules.skipDungeons = skip.contains("dungeons");

  auto protect = spec.getArray("protect");
  if (protect.size() > maxProtect)
    throw WorldConversionException::format("at most {} protect circles, got {}", maxProtect, protect.size());
  for (auto const& circle : protect)
    rules.protect.append({jsonToVec2F(circle.get("center")), circle.getFloat("radius")});

  int width = (int)worldSize[0];
  int height = (int)worldSize[1];
  auto area = spec.get("area");
  if (area.isType(Json::Type::String)) {
    int yMin = area.toString() == "surface" ? clamp(surfaceMinY, 0, height) : 0;
    rects.append(RectI(0, yMin, width, height));
  } else {
    RectI rect(area.getInt(0), area.getInt(1), area.getInt(2), area.getInt(3));
    rect.setYMin(std::max(rect.yMin(), 0));
    rect.setYMax(std::min(rect.yMax(), height));
    if (rect.width() >= width) {
      rect.setXMin(0);
      rect.setXMax(width);
      rects.append(rect);
    } else {
      for (auto const& split : WorldGeometry(worldSize).splitRect(rect))
        rects.append(split);
    }
  }
  rects.filter([](RectI const& r) { return !r.isEmpty(); });
  if (rects.empty())
    throw WorldConversionException("area is outside the world");

  // Progress total: sectors overlapping the area.
  sectorsTotal = sectors().size();
}

size_t WorldConversionJob::sectorIndex(Sector const& sector) const {
  return sector[1] * grid[0] + sector[0];
}

bool WorldConversionJob::contains(Sector const& sector) const {
  if (sector[0] >= grid[0] || sector[1] >= grid[1])
    return false;
  // world size is only needed for the last (partial) sector column / row;
  // the overlap with rects inside the world is the same for a full region.
  RectI region = RectI::withSize(Vec2I((int)(sector[0] * WorldSectorSize), (int)(sector[1] * WorldSectorSize)), Vec2I::filled(WorldSectorSize));
  for (auto const& rect : rects) {
    if (!region.overlap(rect).isEmpty())
      return true;
  }
  return false;
}

bool WorldConversionJob::isDone(Sector const& sector) const {
  if (status == WorldConversionStatus::Complete)
    return true;
  size_t index = sectorIndex(sector);
  if (index / 8 >= done.size())
    return false;
  return (done[index / 8] >> (index % 8)) & 1;
}

void WorldConversionJob::markDone(Sector const& sector) {
  size_t index = sectorIndex(sector);
  if (index / 8 >= done.size() || isDone(sector))
    return;
  done[index / 8] |= (char)(1 << (index % 8));
  ++sectorsDone;
  if (sectorsDone >= sectorsTotal) {
    status = WorldConversionStatus::Complete;
    done = ByteArray();
  }
}

List<RectI> WorldConversionJob::overlap(RectI const& sectorRegion) const {
  List<RectI> result;
  for (auto const& rect : rects) {
    auto o = sectorRegion.overlap(rect);
    if (!o.isEmpty())
      result.append(o);
  }
  return result;
}

List<WorldConversionJob::Sector> WorldConversionJob::sectors() const {
  List<Sector> result;
  ByteArray seen((grid[0] * grid[1] + 7) / 8, 0);
  for (auto const& rect : rects) {
    size_t x0 = rect.xMin() / WorldSectorSize;
    size_t x1 = (rect.xMax() - 1) / WorldSectorSize;
    size_t y0 = rect.yMin() / WorldSectorSize;
    size_t y1 = (rect.yMax() - 1) / WorldSectorSize;
    for (size_t y = y0; y <= y1 && y < grid[1]; ++y) {
      for (size_t x = x0; x <= x1 && x < grid[0]; ++x) {
        size_t index = y * grid[0] + x;
        if ((seen[index / 8] >> (index % 8)) & 1)
          continue;
        seen[index / 8] |= (char)(1 << (index % 8));
        result.append(Sector(x, y));
      }
    }
  }
  return result;
}

Json WorldConversionJob::describe() const {
  return JsonObject{
    {"id", id},
    {"seq", seq},
    {"status", WorldConversionStatusNames.getRight(status)},
    {"error", jsonFromMaybe(error)},
    {"sectorsDone", sectorsDone},
    {"sectorsTotal", sectorsTotal},
    {"progress", sectorsTotal ? (double)sectorsDone / sectorsTotal : 1.0},
    {"tilesChanged", tilesChanged},
    {"spec", spec}
  };
}

Json WorldConversionJob::toJson() const {
  return JsonObject{
    {"id", id},
    {"seq", seq},
    {"spec", spec},
    {"status", WorldConversionStatusNames.getRight(status)},
    {"error", jsonFromMaybe(error)},
    {"grid", JsonArray{grid[0], grid[1]}},
    {"done", status == WorldConversionStatus::Complete ? Json() : Json(base64Encode(done))},
    {"sectorsDone", sectorsDone},
    {"tilesChanged", tilesChanged}
  };
}

WorldConversionJob WorldConversionJob::fromJson(Json const& json, Vec2U const& worldSize, int surfaceMinY, size_t maxProtect) {
  WorldConversionJob job;
  job.id = json.getString("id");
  job.seq = json.getUInt("seq");
  job.spec = json.get("spec");
  job.status = WorldConversionStatusNames.getLeft(json.getString("status"));
  job.error = json.optString("error");
  job.sectorsDone = json.getUInt("sectorsDone", 0);
  job.tilesChanged = json.getUInt("tilesChanged", 0);
  Vec2S storedGrid(json.get("grid").getUInt(0), json.get("grid").getUInt(1));
  if (auto done = json.optString("done"))
    job.done = base64Decode(*done);

  try {
    job.compile(worldSize, surfaceMinY, maxProtect);
    if (storedGrid != job.grid)
      throw WorldConversionException::format("world sector grid changed from {} to {}", storedGrid, job.grid);
    if (job.status != WorldConversionStatus::Complete && job.done.size() != (job.grid[0] * job.grid[1] + 7) / 8)
      throw WorldConversionException("sector bitset does not match the world size");
    // A job stored in Error state is retried: the cause may have been fixed
    // (asset back).  Recount from the bitset, the stored count is a cache.
    if (job.status != WorldConversionStatus::Complete) {
      job.status = WorldConversionStatus::Active;
      job.error.reset();
      job.sectorsDone = 0;
      for (auto const& sector : job.sectors()) {
        if (job.isDone(sector))
          ++job.sectorsDone;
      }
      if (job.sectorsDone >= job.sectorsTotal) {
        job.status = WorldConversionStatus::Complete;
        job.done = ByteArray();
      }
    }
  } catch (WorldConversionException const& e) {
    if (job.status != WorldConversionStatus::Complete) {
      job.status = WorldConversionStatus::Error;
      job.error = WorldConversion::reason(e);
    }
    job.grid = storedGrid;
  }
  return job;
}

WorldConversionJob* WorldConversionState::job(String const& id) {
  for (auto& job : jobs) {
    if (job.id == id)
      return &job;
  }
  return nullptr;
}

WorldConversionJob const* WorldConversionState::job(String const& id) const {
  for (auto const& job : jobs) {
    if (job.id == id)
      return &job;
  }
  return nullptr;
}

bool WorldConversionState::anyActive() const {
  for (auto const& job : jobs) {
    if (job.active())
      return true;
  }
  return false;
}

bool WorldConversionState::persistent() const {
  return !jobs.empty() || nextSeq > 1;
}

Json WorldConversionState::toJson() const {
  JsonArray jobsJson;
  for (auto const& job : jobs)
    jobsJson.append(job.toJson());
  return JsonObject{
    {"version", WorldConversion::StateVersion},
    {"nextSeq", nextSeq},
    {"jobs", jobsJson}
  };
}

WorldConversionState WorldConversionState::fromJson(Json const& json, Vec2U const& worldSize, int surfaceMinY, size_t maxProtect) {
  WorldConversionState state;
  if (json.isNull())
    return state;
  auto version = json.getInt("version", 0);
  if (version != WorldConversion::StateVersion)
    throw WorldConversionException::format("world metadata sb2Conversion has unknown version {} (this build knows {})", version, WorldConversion::StateVersion);
  try {
    state.nextSeq = json.getUInt("nextSeq", 1);
    for (auto const& jobJson : json.getArray("jobs", JsonArray()))
      state.jobs.append(WorldConversionJob::fromJson(jobJson, worldSize, surfaceMinY, maxProtect));
  } catch (WorldConversionException const&) {
    throw;
  } catch (std::exception const& e) {
    throw WorldConversionException("world metadata sb2Conversion is malformed", e);
  }
  return state;
}

String WorldConversion::reason(std::exception const& e) {
  String text = e.what();
  if (text.beginsWith("(")) {
    auto end = text.find(") ");
    if (end != NPos)
      text = text.substr(end + 2);
  }
  return text;
}

bool WorldConversion::skipTile(ServerTile const& tile, WorldConversionRules const& rules, function<bool(DungeonId)> const& protectedDungeon) {
  DungeonId dungeonId = tile.dungeonId;
  if (dungeonId == ConstructionDungeonId)
    return true;
  if (rules.skipModified && dungeonId == DestroyedBlockDungeonId)
    return true;
  if (rules.skipDungeons && dungeonId != NoDungeonId && dungeonId != DestroyedBlockDungeonId)
    return true;
  // Something (object material space, plant) is rooted here: converting the
  // tile would break it.
  if (tile.rootSource)
    return true;
  if (dungeonId != NoDungeonId && protectedDungeon && protectedDungeon(dungeonId))
    return true;
  return false;
}

WorldConversionTileResult WorldConversion::convertTile(ServerTile& tile, WorldConversionRules const& rules,
    MaterialDatabase const& materials, function<MaterialHue(BiomeIndex, MaterialId)> const& hueShift) {
  WorldConversionTileResult result;
  auto materialDatabase = &materials;

  // mods first, on the original mods
  if (!rules.mods.empty()) {
    if (auto to = rules.mods.ptr(tile.foregroundMod)) {
      if (*to == NoModId || materialDatabase->supportsMod(tile.foreground, *to)) {
        tile.foregroundMod = *to;
        tile.foregroundModHueShift = 0;
        result.foreground = true;
      }
    }
    if (auto to = rules.mods.ptr(tile.backgroundMod)) {
      if (*to == NoModId || materialDatabase->supportsMod(tile.background, *to)) {
        tile.backgroundMod = *to;
        tile.backgroundModHueShift = 0;
        result.background = true;
      }
    }
  }

  // liquids, on the original liquid
  if (!rules.liquids.empty() && tile.liquid.liquid != EmptyLiquidId) {
    if (auto to = rules.liquids.ptr(tile.liquid.liquid)) {
      if (*to == EmptyLiquidId)
        tile.liquid = LiquidStore();
      else
        tile.liquid.liquid = *to;
      result.liquid = true;
    }
  }

  if (!rules.materials.empty()) {
    auto setBackground = [&](MaterialId material) {
      if (material == tile.background)
        return;
      tile.background = material;
      tile.backgroundColorVariant = DefaultMaterialColorVariant;
      tile.backgroundHueShift = isRealMaterial(material) ? hueShift(tile.blockBiomeIndex, material) : 0;
      if (!isRealMaterial(material) || (isRealMod(tile.backgroundMod) && !materialDatabase->supportsMod(material, tile.backgroundMod))) {
        tile.backgroundMod = NoModId;
        tile.backgroundModHueShift = 0;
      }
      result.background = true;
    };

    if (auto target = rules.materials.ptr(tile.background)) {
      if (target->liquid == EmptyLiquidId)
        setBackground(target->material);
      else if (target->background)
        setBackground(*target->background);
    }

    if (auto target = rules.materials.ptr(tile.foreground)) {
      if (target->liquid != EmptyLiquidId) {
        tile.foreground = EmptyMaterialId;
        tile.foregroundHueShift = 0;
        tile.foregroundColorVariant = DefaultMaterialColorVariant;
        tile.foregroundMod = NoModId;
        tile.foregroundModHueShift = 0;
        tile.updateCollision(CollisionKind::None);
        tile.liquid = LiquidStore::filled(target->liquid, 1.0f);
        result.liquid = true;
      } else {
        MaterialId material = target->material;
        tile.foreground = material;
        tile.foregroundColorVariant = DefaultMaterialColorVariant;
        tile.foregroundHueShift = isRealMaterial(material) ? hueShift(tile.blockBiomeIndex, material) : 0;
        if (!isRealMaterial(material) || (isRealMod(tile.foregroundMod) && !materialDatabase->supportsMod(material, tile.foregroundMod))) {
          tile.foregroundMod = NoModId;
          tile.foregroundModHueShift = 0;
        }
        bool hadLiquid = tile.liquid.liquid != EmptyLiquidId;
        tile.updateCollision(materialDatabase->materialCollisionKind(material));
        if (materialDatabase->blocksLiquidFlow(material))
          tile.liquid = LiquidStore();
        if (hadLiquid && tile.liquid.liquid == EmptyLiquidId)
          result.liquid = true;
      }
      result.foreground = true;
    }
  }

  return result;
}

}
