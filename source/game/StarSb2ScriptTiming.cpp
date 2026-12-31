// sb2: F18 - per-entity script update timing, see StarSb2ScriptTiming.hpp.

#include "StarSb2ScriptTiming.hpp"
#include "StarWorldServer.hpp"
#include "StarEntity.hpp"
#include "StarRoot.hpp"
#include "StarConfiguration.hpp"
#include "StarLogging.hpp"
#include "StarFile.hpp"
#include "StarTime.hpp"
#include "StarThread.hpp"

#include <chrono>

namespace Star {

Sb2ScriptStats::Sb2ScriptStats(double windowSeconds, size_t maxSamplesPerEntity)
  : m_windowSeconds(max(windowSeconds, 1.0)), m_maxSamples(max<size_t>(maxSamplesPerEntity, 1)) {}

double Sb2ScriptStats::windowSeconds() const {
  return m_windowSeconds;
}

void Sb2ScriptStats::setWindowSeconds(double windowSeconds) {
  m_windowSeconds = max(windowSeconds, 1.0);
}

bool Sb2ScriptStats::needsInfo(String const& world, EntityId entityId, uint64_t token) const {
  auto w = m_worlds.find(world);
  if (w == m_worlds.end())
    return true;
  auto e = w->second.entities.find(entityId);
  if (e == w->second.entities.end())
    return true;
  return !e->second.described || e->second.token != token;
}

void Sb2ScriptStats::setInfo(String const& world, EntityId entityId, uint64_t token, EntityInfo info) {
  auto& record = m_worlds[world].entities[entityId];
  if (record.described && record.token != token) {
    // entity id reused by another entity instance
    record.samples.clear();
    record.calls.clear();
  }
  record.token = token;
  record.described = true;
  record.info = std::move(info);
}

Sb2ScriptStats::Bucket& Sb2ScriptStats::bucket(WorldRecord& world, double now) {
  int64_t second = (int64_t)std::floor(now);
  if (world.buckets.empty() || world.buckets.last().second < second) {
    Bucket b;
    b.second = second;
    world.buckets.append(b);
  }
  // samples are expected in time order; an out of order sample lands in the
  // newest bucket
  return world.buckets.last();
}

void Sb2ScriptStats::pruneDeque(Deque<Sample>& samples, double now) const {
  double cutoff = now - m_windowSeconds;
  while (!samples.empty() && samples.first().time < cutoff)
    samples.takeFirst();
}

void Sb2ScriptStats::pruneBuckets(Deque<Bucket>& buckets, double now) const {
  // a bucket [s, s+1) is kept while it overlaps the window
  double cutoff = now - m_windowSeconds;
  while (!buckets.empty() && (double)buckets.first().second + 1.0 <= cutoff)
    buckets.takeFirst();
}

void Sb2ScriptStats::sweep(WorldRecord& world, double now) {
  if (now - world.lastSweep < m_windowSeconds)
    return;
  world.lastSweep = now;
  List<EntityId> dead;
  for (auto& pair : world.entities) {
    pruneDeque(pair.second.samples, now);
    pruneDeque(pair.second.calls, now);
    if (pair.second.active && pair.second.samples.empty() && pair.second.calls.empty())
      dead.append(pair.first);
  }
  for (auto id : dead)
    world.entities.remove(id);
}

void Sb2ScriptStats::addSample(String const& world, EntityId entityId, double now, double micros) {
  auto& w = m_worlds[world];
  auto& b = bucket(w, now);
  b.updates += 1;
  b.micros += micros;

  auto& record = w.entities[entityId];
  record.active = true;
  record.samples.append({now, (float)micros});
  if (record.samples.size() > m_maxSamples)
    record.samples.takeFirst();
  pruneDeque(record.samples, now);
}

void Sb2ScriptStats::addScriptedCall(String const& world, EntityId entityId, double now, double micros) {
  auto& w = m_worlds[world];
  bucket(w, now).calls += 1;

  auto& record = w.entities[entityId];
  record.active = true;
  record.calls.append({now, (float)micros});
  if (record.calls.size() > m_maxSamples)
    record.calls.takeFirst();
  pruneDeque(record.calls, now);
}

void Sb2ScriptStats::addTick(String const& world, double now) {
  auto& w = m_worlds[world];
  bucket(w, now).ticks += 1;
  pruneBuckets(w.buckets, now);
  sweep(w, now);
}

void Sb2ScriptStats::reset() {
  m_worlds.clear();
}

double Sb2ScriptStats::percentile(List<double> const& sorted, double p) {
  if (sorted.empty())
    return 0.0;
  // nearest rank: ceil(p/100 * n), 1-based
  double rank = std::ceil(clamp(p, 0.0, 100.0) / 100.0 * (double)sorted.size());
  size_t index = rank < 1.0 ? 0 : (size_t)rank - 1;
  return sorted[min(index, sorted.size() - 1)];
}

Sb2ScriptStats::WorldReport Sb2ScriptStats::summarize(String const& name, WorldRecord const& world, double now) const {
  WorldReport r;
  r.world = name;
  double cutoff = now - m_windowSeconds;
  for (auto const& b : world.buckets) {
    if ((double)b.second + 1.0 <= cutoff || (double)b.second > now)
      continue;
    r.ticks += b.ticks;
    r.updates += b.updates;
    r.totalMs += b.micros / 1000.0;
    r.scriptedCalls += b.calls;
  }
  r.msPerTick = r.ticks ? r.totalMs / (double)r.ticks : 0.0;
  r.scriptedCallsPerSecond = (double)r.scriptedCalls / m_windowSeconds;
  return r;
}

Maybe<Sb2ScriptStats::WorldReport> Sb2ScriptStats::worldSummary(String const& world, double now) const {
  auto w = m_worlds.find(world);
  if (w == m_worlds.end())
    return {};
  return summarize(world, w->second, now);
}

Sb2ScriptStats::Report Sb2ScriptStats::report(double now, size_t topPaths, size_t topEntities) const {
  Report report;
  report.windowSeconds = m_windowSeconds;
  double cutoff = now - m_windowSeconds;

  struct PathAccum {
    PathReport report;
    List<double> samples;
  };
  StringMap<PathAccum> paths;

  for (auto const& wpair : m_worlds) {
    WorldReport wr = summarize(wpair.first, wpair.second, now);
    report.worlds.append(wr);

    for (auto const& epair : wpair.second.entities) {
      auto const& record = epair.second;
      List<double> samples;
      for (auto const& s : record.samples) {
        if (s.time >= cutoff && s.time <= now)
          samples.append(s.micros);
      }
      uint64_t calls = 0;
      double callMicros = 0.0;
      for (auto const& c : record.calls) {
        if (c.time >= cutoff && c.time <= now) {
          ++calls;
          callMicros += c.micros;
        }
      }
      if (samples.empty() && calls == 0)
        continue;

      EntityInfo info = record.info;
      if (!record.described)
        info.type = "unknown";

      EntityReport er;
      er.world = wpair.first;
      er.entityId = epair.first;
      er.info = info;
      er.updates = samples.size();
      double total = 0.0;
      for (double s : samples)
        total += s;
      er.totalMs = total / 1000.0;
      er.msPerTick = wr.ticks ? er.totalMs / (double)wr.ticks : 0.0;
      er.scriptedCalls = calls;
      er.scriptedCallMs = callMicros / 1000.0;

      String key = info.type + "|" + info.scripts;
      auto& acc = paths[key];
      if (acc.report.entities == 0) {
        acc.report.type = info.type;
        acc.report.scripts = info.scripts;
      }
      acc.report.entities += 1;
      acc.report.updates += samples.size();
      acc.report.totalMs += er.totalMs;
      acc.report.msPerTick += er.msPerTick;
      acc.report.scriptedCalls += calls;
      acc.report.scriptedCallMs += er.scriptedCallMs;
      acc.samples.appendAll(samples);

      sort(samples);
      er.p50Us = percentile(samples, 50);
      er.p95Us = percentile(samples, 95);
      er.p99Us = percentile(samples, 99);
      er.maxUs = samples.empty() ? 0.0 : samples.last();
      report.entities.append(std::move(er));
    }
  }

  for (auto& pair : paths) {
    auto& acc = pair.second;
    sort(acc.samples);
    acc.report.p50Us = percentile(acc.samples, 50);
    acc.report.p95Us = percentile(acc.samples, 95);
    acc.report.p99Us = percentile(acc.samples, 99);
    acc.report.maxUs = acc.samples.empty() ? 0.0 : acc.samples.last();
    report.paths.append(std::move(acc.report));
  }

  sort(report.worlds, [](WorldReport const& a, WorldReport const& b) { return a.totalMs > b.totalMs; });
  sort(report.paths, [](PathReport const& a, PathReport const& b) {
      if (a.totalMs != b.totalMs)
        return a.totalMs > b.totalMs;
      return a.scriptedCallMs > b.scriptedCallMs;
    });
  sort(report.entities, [](EntityReport const& a, EntityReport const& b) {
      if (a.totalMs != b.totalMs)
        return a.totalMs > b.totalMs;
      return a.scriptedCallMs > b.scriptedCallMs;
    });
  if (topPaths && report.paths.size() > topPaths)
    report.paths.resize(topPaths);
  if (topEntities && report.entities.size() > topEntities)
    report.entities.resize(topEntities);
  return report;
}

Json Sb2ScriptStats::reportToJson(Report const& report) {
  JsonArray worlds;
  for (auto const& w : report.worlds) {
    worlds.append(JsonObject{
        {"world", w.world},
        {"ticks", w.ticks},
        {"updates", w.updates},
        {"totalMs", w.totalMs},
        {"msPerTick", w.msPerTick},
        {"scriptedCalls", w.scriptedCalls},
        {"scriptedCallsPerSecond", w.scriptedCallsPerSecond}
      });
  }
  JsonArray paths;
  for (auto const& p : report.paths) {
    paths.append(JsonObject{
        {"type", p.type},
        {"scripts", p.scripts},
        {"entities", (uint64_t)p.entities},
        {"updates", p.updates},
        {"totalMs", p.totalMs},
        {"msPerTick", p.msPerTick},
        {"p50Us", p.p50Us},
        {"p95Us", p.p95Us},
        {"p99Us", p.p99Us},
        {"maxUs", p.maxUs},
        {"scriptedCalls", p.scriptedCalls},
        {"scriptedCallMs", p.scriptedCallMs}
      });
  }
  JsonArray entities;
  for (auto const& e : report.entities) {
    entities.append(JsonObject{
        {"world", e.world},
        {"entityId", e.entityId},
        {"type", e.info.type},
        {"name", e.info.name},
        {"scripts", e.info.scripts},
        {"updates", e.updates},
        {"totalMs", e.totalMs},
        {"msPerTick", e.msPerTick},
        {"p50Us", e.p50Us},
        {"p95Us", e.p95Us},
        {"p99Us", e.p99Us},
        {"maxUs", e.maxUs},
        {"scriptedCalls", e.scriptedCalls},
        {"scriptedCallMs", e.scriptedCallMs}
      });
  }
  return JsonObject{
    {"version", 1},
    {"windowSeconds", report.windowSeconds},
    {"worlds", worlds},
    {"paths", paths},
    {"entities", entities}
  };
}

static String csvField(String const& s) {
  return "\"" + s.replace("\"", "\"\"") + "\"";
}

String Sb2ScriptStats::reportToPathsCsv(Report const& report) {
  String out = "type,scripts,entities,updates,totalMs,msPerTick,p50Us,p95Us,p99Us,maxUs,scriptedCalls,scriptedCallMs\n";
  for (auto const& p : report.paths) {
    out += strf("{},{},{},{},{:.4f},{:.4f},{:.2f},{:.2f},{:.2f},{:.2f},{},{:.4f}\n",
        csvField(p.type), csvField(p.scripts), p.entities, p.updates, p.totalMs, p.msPerTick,
        p.p50Us, p.p95Us, p.p99Us, p.maxUs, p.scriptedCalls, p.scriptedCallMs);
  }
  return out;
}

static String shortScripts(String const& scripts) {
  if (scripts.size() <= 60)
    return scripts;
  return "..." + scripts.substr(scripts.size() - 57);
}

String Sb2ScriptStats::reportToText(Report const& report) {
  String out = strf("sb2perf: window {:.0f} s", report.windowSeconds);
  if (report.worlds.empty())
    return out + ", no samples (is timing on? /sb2perf on)";

  for (auto const& w : report.worlds) {
    out += strf("\n^cyan;{}^reset;: {:.3f} ms/tick script update ({} ticks, {} updates), callScriptedEntity {:.1f}/s",
        w.world, w.msPerTick, w.ticks, w.updates, w.scriptedCallsPerSecond);
  }

  out += strf("\n^yellow;Top {} script paths^reset; (ms/tick | p50/p95/p99/max us | n | calls):", report.paths.size());
  for (auto const& p : report.paths) {
    out += strf("\n{:.3f} | {:.0f}/{:.0f}/{:.0f}/{:.0f} | {}x{} | {} | {} {}",
        p.msPerTick, p.p50Us, p.p95Us, p.p99Us, p.maxUs, p.entities, p.updates, p.scriptedCalls, p.type, shortScripts(p.scripts));
  }

  out += strf("\n^yellow;Top {} entities^reset; (ms/tick | p50/p95/p99/max us | calls):", report.entities.size());
  for (auto const& e : report.entities) {
    out += strf("\n{:.3f} | {:.0f}/{:.0f}/{:.0f}/{:.0f} | {} | {} #{} {} ({})",
        e.msPerTick, e.p50Us, e.p95Us, e.p99Us, e.maxUs, e.scriptedCalls, e.info.type, e.entityId, e.info.name, e.world);
  }
  return out;
}

namespace Sb2ScriptTiming {
  std::atomic<bool> s_enabled{false};

  namespace {
    Mutex s_mutex;
    Sb2ScriptStats s_stats;
    StringMap<double> s_lastLogMap;

    int64_t nowNs() {
      int64_t t = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
      return t ? t : 1;
    }

    double nowSeconds() {
      return (double)nowNs() / 1e9;
    }

    WorldServer* serverWorld(World* world) {
      if (!world || !world->isServer())
        return nullptr;
      return dynamic_cast<WorldServer*>(world);
    }
  }

  void configureFromRoot() {
    auto config = Root::singleton().configuration();
    double window = config->get("sb2ScriptTimingWindow").optDouble().value(10.0);
    bool on = config->get("sb2ScriptTiming").optBool().value(false);
    {
      MutexLocker locker(s_mutex);
      s_stats.setWindowSeconds(window);
    }
    setEnabled(on);
  }

  void setEnabled(bool enabled) {
    s_enabled.store(enabled, std::memory_order_relaxed);
    Logger::info("sb2: script timing {}", enabled ? "on" : "off");
  }

  double windowSeconds() {
    MutexLocker locker(s_mutex);
    return s_stats.windowSeconds();
  }

  int64_t begin(World* world, bool scriptWillRun) {
    if (!scriptWillRun || !enabled() || !world || !world->isServer())
      return 0;
    return nowNs();
  }

  void end(int64_t start, World* world, Entity const* entity, std::function<Sb2ScriptStats::EntityInfo()> const& describe) {
    int64_t stop = nowNs();
    auto server = serverWorld(world);
    if (!server || !entity)
      return;
    double micros = (double)(stop - start) / 1000.0;
    String const& worldId = server->worldId();
    EntityId entityId = entity->entityId();
    uint64_t token = (uint64_t)(uintptr_t)entity;

    MutexLocker locker(s_mutex);
    if (s_stats.needsInfo(worldId, entityId, token)) {
      locker.unlock();
      auto info = describe();
      locker.lock();
      s_stats.setInfo(worldId, entityId, token, std::move(info));
    }
    s_stats.addSample(worldId, entityId, (double)stop / 1e9, micros);
  }

  void endScriptedCall(int64_t start, World* world, EntityId target) {
    int64_t stop = nowNs();
    auto server = serverWorld(world);
    if (!server)
      return;
    MutexLocker locker(s_mutex);
    s_stats.addScriptedCall(server->worldId(), target, (double)stop / 1e9, (double)(stop - start) / 1000.0);
  }

  void tick(String const& worldId) {
    double now = nowSeconds();
    Maybe<Sb2ScriptStats::WorldReport> summary;
    {
      MutexLocker locker(s_mutex);
      s_stats.addTick(worldId, now);
      double& last = s_lastLogMap[worldId];
      if (now - last >= 1.0) {
        last = now;
        summary = s_stats.worldSummary(worldId, now);
      }
    }
    if (summary) {
      LogMap::set(strf("server_{}_script_ms", worldId),
          strf("{:.3f} ms/tick, {} upd, {:.0f} callScriptedEntity/s", summary->msPerTick, summary->updates, summary->scriptedCallsPerSecond));
    }
  }

  void reset() {
    MutexLocker locker(s_mutex);
    s_stats.reset();
    s_lastLogMap.clear();
  }

  Sb2ScriptStats::Report report(size_t topPaths, size_t topEntities) {
    MutexLocker locker(s_mutex);
    return s_stats.report(nowSeconds(), topPaths, topEntities);
  }

  String dump() {
    auto full = report(0, 0);
    String dir = Root::singleton().toStoragePath("sb2_perf");
    if (!File::isDirectory(dir))
      File::makeDirectoryRecursive(dir);
    String stamp = Time::printCurrentDateAndTime("<year>-<month>-<day>_<hours>-<minutes>-<seconds>");
    String jsonPath = File::relativeTo(dir, stamp + ".json");
    File::writeFile(Sb2ScriptStats::reportToJson(full).printJson(2, true), jsonPath);
    File::writeFile(Sb2ScriptStats::reportToPathsCsv(full), File::relativeTo(dir, stamp + "_paths.csv"));
    return jsonPath;
  }

  String joinScripts(StringList const& scripts) {
    return scripts.join(",");
  }
}

}
