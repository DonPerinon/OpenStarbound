#pragma once

// sb2: F18 - per-entity script update timing (measurement G0 of the
// Starbound 2.0 power grid design). Off by default; when off every hook is a
// single relaxed atomic load and one branch.
//
// Two layers:
//  * Sb2ScriptStats - pure, single-threaded rolling-window aggregation with
//    percentiles. No globals, no clocks; unit tested in game_tests.
//  * Sb2ScriptTiming - process-wide, mutex protected instance used by the
//    engine hooks (entity script update, world.callScriptedEntity, world
//    tick) and by the /sb2perf server command.

#include "StarJson.hpp"
#include "StarList.hpp"
#include "StarMap.hpp"
#include "StarGameTypes.hpp"

#include <atomic>
#include <functional>

namespace Star {

STAR_CLASS(World);
STAR_CLASS(Entity);

class Sb2ScriptStats {
public:
  struct EntityInfo {
    String type;     // "object", "npc", "monster", "stagehand", "vehicle"
    String name;     // object name / npc type / monster type / ...
    String scripts;  // script paths joined with ","
  };

  struct WorldReport {
    String world;
    uint64_t ticks = 0;
    uint64_t updates = 0;
    double totalMs = 0.0;
    double msPerTick = 0.0;
    uint64_t scriptedCalls = 0;
    double scriptedCallsPerSecond = 0.0;
  };

  struct PathReport {
    String type;
    String scripts;
    size_t entities = 0;
    uint64_t updates = 0;
    double totalMs = 0.0;
    double msPerTick = 0.0;
    double p50Us = 0.0;
    double p95Us = 0.0;
    double p99Us = 0.0;
    double maxUs = 0.0;
    uint64_t scriptedCalls = 0;
    double scriptedCallMs = 0.0;
  };

  struct EntityReport {
    String world;
    EntityId entityId = NullEntityId;
    EntityInfo info;
    uint64_t updates = 0;
    double totalMs = 0.0;
    double msPerTick = 0.0;
    double p50Us = 0.0;
    double p95Us = 0.0;
    double p99Us = 0.0;
    double maxUs = 0.0;
    uint64_t scriptedCalls = 0;
    double scriptedCallMs = 0.0;
  };

  struct Report {
    double windowSeconds = 0.0;
    List<WorldReport> worlds;
    List<PathReport> paths;      // sorted by totalMs, descending
    List<EntityReport> entities; // sorted by totalMs, descending
  };

  // windowSeconds: length of the rolling window; maxSamplesPerEntity caps the
  // memory per entity (oldest samples are dropped first).
  explicit Sb2ScriptStats(double windowSeconds = 10.0, size_t maxSamplesPerEntity = 4096);

  double windowSeconds() const;
  void setWindowSeconds(double windowSeconds);

  // True if the entity record must be (re)described: unknown key, or the same
  // entity id now belongs to a different entity instance (token).
  bool needsInfo(String const& world, EntityId entityId, uint64_t token) const;
  // Sets the description; if the token changed the old samples are dropped.
  void setInfo(String const& world, EntityId entityId, uint64_t token, EntityInfo info);

  // One script `update` of an entity that took `micros` at time `now` (s).
  void addSample(String const& world, EntityId entityId, double now, double micros);
  // One world.callScriptedEntity targeting `entityId`, taking `micros`.
  void addScriptedCall(String const& world, EntityId entityId, double now, double micros);
  // One server world tick.
  void addTick(String const& world, double now);

  void reset();

  // Rolling window ending at `now`. topPaths / topEntities of 0 = all.
  Report report(double now, size_t topPaths = 0, size_t topEntities = 0) const;
  // Cheap per-world summary (bucketed, no percentiles), for LogMap.
  Maybe<WorldReport> worldSummary(String const& world, double now) const;

  // Nearest-rank percentile of an ascending sorted list, p in [0, 100].
  static double percentile(List<double> const& sorted, double p);

  static Json reportToJson(Report const& report);
  static String reportToPathsCsv(Report const& report);
  static String reportToText(Report const& report);

private:
  struct Sample {
    double time;
    float micros;
  };

  struct EntityRecord {
    uint64_t token = 0;
    bool described = false;
    bool active = false; // had a sample; only active records are swept
    EntityInfo info;
    Deque<Sample> samples;
    Deque<Sample> calls;
  };

  // Per whole second of `now`.
  struct Bucket {
    int64_t second = 0;
    uint64_t ticks = 0;
    uint64_t updates = 0;
    double micros = 0.0;
    uint64_t calls = 0;
  };

  struct WorldRecord {
    HashMap<EntityId, EntityRecord> entities;
    Deque<Bucket> buckets;
    double lastSweep = 0.0;
  };

  Bucket& bucket(WorldRecord& world, double now);
  void pruneDeque(Deque<Sample>& samples, double now) const;
  void pruneBuckets(Deque<Bucket>& buckets, double now) const;
  void sweep(WorldRecord& world, double now);
  WorldReport summarize(String const& name, WorldRecord const& world, double now) const;

  double m_windowSeconds;
  size_t m_maxSamples;
  StringMap<WorldRecord> m_worlds;
};

namespace Sb2ScriptTiming {
  extern std::atomic<bool> s_enabled;

  // The only cost of a hook when timing is off.
  inline bool enabled() {
    return s_enabled.load(std::memory_order_relaxed);
  }

  // Reads "sb2ScriptTiming" (bool, default false) and
  // "sb2ScriptTimingWindow" (seconds, default 10) from the root configuration.
  void configureFromRoot();
  void setEnabled(bool enabled);
  double windowSeconds();

  // Returns a start timestamp (ns, never 0) if the update of an entity in a
  // server world should be timed, 0 otherwise.
  int64_t begin(World* world, bool scriptWillRun);
  // Records the update started by begin(); describe() is called only the
  // first time an entity instance is seen.
  void end(int64_t start, World* world, Entity const* entity, std::function<Sb2ScriptStats::EntityInfo()> const& describe);
  // Records a world.callScriptedEntity that started at `start` (from begin()).
  void endScriptedCall(int64_t start, World* world, EntityId target);
  // Once per server world tick; refreshes LogMap server_<id>_script_ms once
  // per second.
  void tick(String const& worldId);

  void reset();
  Sb2ScriptStats::Report report(size_t topPaths, size_t topEntities);
  // Writes <storage>/sb2_perf/<timestamp>.json and _paths.csv; returns the
  // json path.
  String dump();

  String joinScripts(StringList const& scripts);
}

}
