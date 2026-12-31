#pragma once

// sb2: F48 lazy, budgeted conversion of liquids, materials and mods across
// an area of a world (ice -> water, acid -> water, lava -> stone).  Design:
// docs/terraforming.md sections 8, 12, 13, 15, 17 and 18 in the sb2 mod
// repository, engine row F48.
//
// A job is queued once (world.queueConversion).  Sectors that are loaded and
// fully generated are converted a few at a time within a per tick budget;
// sectors that are not loaded are converted when they load.  Every job keeps
// a bitset of the sectors it already converted, so a sector is never
// converted twice by the same job.  Jobs and their bitsets live in the world
// metadata ("sb2Conversion"), so a save and reload in the middle of a job
// continues where it stopped.
//
// Player built tiles (ConstructionDungeonId) and tiles of protected dungeons
// are never touched.
//
// This header holds the pure parts (config, job spec and its compiled form,
// persisted state, the per tile rule) so they can be tested without a world.
// WorldServer owns one WorldConversionState and drives it
// (WorldServer::updateConversions).

#include "StarWorldTiles.hpp"
#include "StarWorldGeometry.hpp"


namespace Star {

STAR_CLASS(MaterialDatabase);

STAR_EXCEPTION(WorldConversionException, StarException);

// /configs/sb2_world_conversion.config
struct WorldConversionConfig {
  // Master switch.  The fork ships it false: world.queueConversion answers
  // "disabled", queued jobs of a world are kept but not processed, and
  // reapplyBiome keeps its upstream behaviour.
  bool enabled = false;
  // Budget of the loaded sector pass, per server tick.  Work is done in whole
  // sectors (at least one per tick when there is work), so a tick can exceed
  // the tile budget by less than one sector (1024 tiles).  The fidelity
  // settings "conversionTilesPerTick" / "conversionMsPerTick" override these.
  unsigned tilesPerTick = 4096;
  double msPerTick = 1.0;
  // Most jobs a world keeps (active, complete and failed).  Queueing on a
  // full list forgets the oldest complete job; with no complete job the
  // queue is refused.
  size_t maxJobs = 8;
  // Most protect circles per job.
  size_t maxProtect = 16;
  // F21 change: the vanilla biome reapplication (FU terraformer,
  // triggerTerraformSector) leaves player built tiles and protected dungeons
  // alone.  Only while `enabled`.
  bool reapplyBiomeFilter = true;

  // Throws WorldConversionException on an unknown schema_version or bad
  // values.  A null Json gives the defaults.
  static WorldConversionConfig fromJson(Json const& json);
};

enum class WorldConversionStatus : uint8_t {
  Active,
  Complete,
  // A name of the spec no longer resolves (asset removed) or the world size
  // changed.  The job is kept unchanged, never processed, and reported.
  Error
};
extern EnumMap<WorldConversionStatus> const WorldConversionStatusNames;

struct WorldConversionMaterialTarget {
  // EmptyMaterialId when the tile becomes a liquid or "none".
  MaterialId material = EmptyMaterialId;
  // Foreground only: the tile becomes this liquid (full level).
  LiquidId liquid = EmptyLiquidId;
  // With a liquid target: what the background layer of the same material
  // becomes (none keeps it).
  Maybe<MaterialId> background;
};

// Compiled mapping tables.  Each mapping is applied to the original value of
// the tile, once (no chains).
struct WorldConversionRules {
  // to EmptyLiquidId removes the liquid
  HashMap<LiquidId, LiquidId> liquids;
  HashMap<MaterialId, WorldConversionMaterialTarget> materials;
  // to NoModId removes the mod
  HashMap<ModId, ModId> mods;

  bool skipModified = true;
  bool skipDungeons = false;

  struct Circle {
    Vec2F center;
    float radius;
  };
  List<Circle> protect;
};

// What happened to one tile.
struct WorldConversionTileResult {
  bool foreground = false;
  bool background = false;
  bool liquid = false;
  bool changed() const { return foreground || background || liquid; }
};

struct WorldConversionJob {
  typedef Vec2S Sector;

  String id;
  uint64_t seq = 0;
  // Normalized spec as given (names, not ids), persisted and recompiled on
  // load so asset id changes cannot corrupt a job.
  Json spec;

  WorldConversionStatus status = WorldConversionStatus::Active;
  Maybe<String> error;

  // Compiled from spec.
  WorldConversionRules rules;
  // Area in tile coordinates, inside the world (x wrap already split).
  List<RectI> rects;

  // Sector grid of the world and the converted sectors of the area.
  Vec2S grid;
  ByteArray done;
  size_t sectorsDone = 0;
  size_t sectorsTotal = 0;
  uint64_t tilesChanged = 0;

  // Normalizes and compiles a spec from Lua (throws WorldConversionException
  // with a readable reason).  surfaceMinY is the lowest tile row of area
  // "surface".
  static WorldConversionJob create(Json const& spec, uint64_t seq, Vec2U const& worldSize, int surfaceMinY, size_t maxProtect);

  bool active() const { return status == WorldConversionStatus::Active; }
  bool contains(Sector const& sector) const;
  bool isDone(Sector const& sector) const;
  void markDone(Sector const& sector);
  // Area overlap of the sector region, empty rects dropped.
  List<RectI> overlap(RectI const& sectorRegion) const;
  // Every sector of the area (for the progress total and queueing).
  List<Sector> sectors() const;

  // Lua view of world.conversionStatus(id).
  Json describe() const;

  Json toJson() const;
  // Recompiles the spec; a spec that no longer compiles gives a job in Error
  // state that keeps its persisted progress.  Throws only on a malformed
  // record.
  static WorldConversionJob fromJson(Json const& json, Vec2U const& worldSize, int surfaceMinY, size_t maxProtect);

private:
  void compile(Vec2U const& worldSize, int surfaceMinY, size_t maxProtect);
  size_t sectorIndex(Sector const& sector) const;
};

// Persisted in the world metadata under "sb2Conversion".
struct WorldConversionState {
  uint64_t nextSeq = 1;
  List<WorldConversionJob> jobs;

  WorldConversionJob* job(String const& id);
  WorldConversionJob const* job(String const& id) const;
  bool anyActive() const;
  // Worth writing to the metadata (jobs or a used sequence).
  bool persistent() const;

  Json toJson() const;
  // Throws WorldConversionException on an unknown version (no silent
  // corruption: the world refuses to load rather than losing the jobs).
  static WorldConversionState fromJson(Json const& json, Vec2U const& worldSize, int surfaceMinY, size_t maxProtect);
};

namespace WorldConversion {
  int const StateVersion = 1;

  // Message of an exception without the "(ExceptionType) " prefix.
  String reason(std::exception const& e);

  // True when the tile must never be changed by a conversion: player built
  // (ConstructionDungeonId), a protected dungeon, and per the job's skip
  // list player modified (DestroyedBlockDungeonId) or any dungeon.
  bool skipTile(ServerTile const& tile, WorldConversionRules const& rules, function<bool(DungeonId)> const& protectedDungeon);

  // Applies the rules to one tile in place.  hueShift gives the biome hue of
  // a new material.  Collision is updated with updateCollision; the caller
  // sends the tile to the clients and wakes liquids, falling blocks and
  // collision.
  WorldConversionTileResult convertTile(ServerTile& tile, WorldConversionRules const& rules,
      MaterialDatabase const& materials, function<MaterialHue(BiomeIndex, MaterialId)> const& hueShift);
}

}
