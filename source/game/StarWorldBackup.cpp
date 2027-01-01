#include "StarWorldBackup.hpp"
#include "StarBTreeDatabase.hpp"
#include "StarFile.hpp"
#include "StarTime.hpp"
#include "StarThread.hpp"
#include "StarLogging.hpp"
#include "StarRoot.hpp"
#include "StarAssets.hpp"
#include "StarJsonExtra.hpp"
#include "StarLexicalCast.hpp"

namespace Star {

char const* const WorldBackup::DirectoryName = "sb2_backups";

namespace {

char const* const WorldExtension = ".world";
char const* const PartialSuffix = ".partial";
char const* const ConfigPath = "/configs/sb2_world_backup.config";

Mutex s_gateMutex;
HashMap<String, weak_ptr<WorldBackupCommitGate>> s_gates;

String gateKey(String const& worldFile) {
  String path;
  try {
    path = File::fullPath(worldFile);
  } catch (std::exception const&) {
    path = worldFile;
  }
  path = path.replace("\\", "/");
#ifdef STAR_SYSTEM_WINDOWS
  path = path.toLower();
#endif
  return path;
}

bool endsWith(String const& s, String const& suffix) {
  return s.utf8Size() >= suffix.utf8Size() && s.utf8().compare(s.utf8Size() - suffix.utf8Size(), suffix.utf8Size(), suffix.utf8()) == 0;
}

String stripSuffix(String const& s, String const& suffix) {
  return String(s.utf8().substr(0, s.utf8Size() - suffix.utf8Size()));
}

Maybe<String> reduceName(String const& name, size_t maxLength) {
  std::string out;
  bool meaningful = false;
  for (char c : name.utf8()) {
    if (out.size() >= maxLength)
      break;
    if (c >= 'A' && c <= 'Z')
      c = c - 'A' + 'a';
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
      meaningful = true;
      out.push_back(c);
    } else if (c == '_' || c == '-') {
      out.push_back(c);
    } else {
      out.push_back('_');
    }
  }
  if (!meaningful)
    return {};
  return String(out);
}

// Copies the first `bytes` bytes of source into target (truncated), syncs.
void copyBytes(String const& source, String const& target, uint64_t bytes, size_t chunkBytes) {
  auto in = File::open(source, IOMode::Read);
  if ((uint64_t)in->size() < bytes)
    throw WorldBackupException::format("'{}' is {} bytes, expected at least {}", source, in->size(), bytes);
  auto out = File::open(target, IOMode::Write | IOMode::Truncate);
  ByteArray buffer(std::max<size_t>(chunkBytes, 4096), 0);
  uint64_t done = 0;
  while (done < bytes) {
    size_t n = (size_t)std::min<uint64_t>(buffer.size(), bytes - done);
    in->readFullAbsolute((StreamOffset)done, buffer.ptr(), n);
    out->writeFull(buffer.ptr(), n);
    done += n;
  }
  out->sync();
  out->close();
  in->close();
  if ((uint64_t)File::fileSize(target) != bytes)
    throw WorldBackupException::format("copy '{}' is {} bytes, expected {}", target, File::fileSize(target), bytes);
}

void removeQuietly(String const& path) {
  try {
    if (File::isFile(path))
      File::remove(path);
  } catch (std::exception const& e) {
    Logger::error("WorldBackup: could not remove '{}': {}", path, outputException(e, false));
  }
}

struct HoldGuard {
  WorldBackupCommitGatePtr gate;
  bool held = false;

  void acquire() {
    if (gate->holds.fetch_add(1) == 0)
      gate->holdStartMs = Time::monotonicMilliseconds();
    held = true;
  }
  void release() {
    if (held) {
      gate->holds.fetch_sub(1);
      held = false;
    }
  }
  ~HoldGuard() { release(); }
};

struct Job {
  WorldBackup::Status status;
  ThreadFunction<void> thread;
  int64_t finishedAt = 0;
};

Mutex s_jobMutex;
ConditionVariable s_jobCondition;
Map<WorldBackup::Handle, shared_ptr<Job>> s_jobs;
WorldBackup::Handle s_nextHandle = 1;
size_t const MaxKeptJobs = 256;

// Joins finished job threads and forgets the oldest finished jobs beyond
// MaxKeptJobs.  Called with s_jobMutex held.
void reapJobs() {
  for (auto& p : s_jobs) {
    if (p.second->status.state != WorldBackup::State::Pending && p.second->thread && !p.second->thread.isRunning()) {
      try {
        p.second->thread.finish();
      } catch (std::exception const& e) {
        Logger::error("WorldBackup: job {} thread error: {}", p.first, outputException(e, false));
      }
    }
  }
  while (s_jobs.size() > MaxKeptJobs) {
    auto it = s_jobs.begin();
    while (it != s_jobs.end() && (it->second->status.state == WorldBackup::State::Pending || it->second->thread.isRunning()))
      ++it;
    if (it == s_jobs.end())
      break;
    s_jobs.erase(it);
  }
}

}

WorldBackupStorageLink::~WorldBackupStorageLink() {
  if (m_gate)
    m_gate->openStorages.fetch_sub(1);
}

void WorldBackupStorageLink::attach(IODevicePtr const& device) {
  if (m_gate)
    return;
  auto file = dynamic_pointer_cast<File>(device);
  if (!file || !WorldBackup::worldKey(file->fileName()))
    return;
  m_file = file->fileName();
  m_gate = WorldBackup::commitGate(*m_file);
  m_gate->openStorages.fetch_add(1);
  try {
    m_maxHoldMs = WorldBackup::settings().maxHoldMs;
  } catch (std::exception const& e) {
    Logger::error("WorldBackup: {}", outputException(e, false));
  }
}

Maybe<String> const& WorldBackupStorageLink::file() const {
  return m_file;
}

bool WorldBackupStorageLink::commitDeferred() {
  if (!m_gate || m_gate->holds.load() <= 0) {
    m_deferLogged = false;
    return false;
  }
  int64_t heldMs = Time::monotonicMilliseconds() - m_gate->holdStartMs.load();
  if (heldMs >= m_maxHoldMs) {
    Logger::warn("WorldBackup: backup of {} has held commits for {} ms, committing anyway (the backup will fail)", *m_file, heldMs);
    return false;
  }
  if (!m_deferLogged) {
    Logger::debug("WorldBackup: commit of {} deferred while a backup copies it", *m_file);
    m_deferLogged = true;
  }
  return true;
}

void WorldBackupStorageLink::commit(function<void()> const& commitFunction) {
  if (!m_gate)
    return commitFunction();
  m_gate->sequence.fetch_add(1);
  auto done = finally([this]() { m_gate->sequence.fetch_add(1); });
  commitFunction();
}

WorldBackup::Settings WorldBackup::parseSettings(Json const& config) {
  Settings settings;
  if (!config.isType(Json::Type::Object))
    return settings;
  auto version = config.getInt("schema_version", 1);
  if (version != 1)
    throw WorldBackupException::format("sb2_world_backup.config: unknown schema_version {}", version);
  settings.enabled = config.getBool("enabled", settings.enabled);
  settings.keepPerWorld = (unsigned)std::max<int64_t>(1, config.getInt("keep_per_world", settings.keepPerWorld));
  settings.maxTotalBytes = (uint64_t)std::max<double>(1.0, config.getDouble("max_total_mb", settings.maxTotalBytes / (1024.0 * 1024.0)) * 1024.0 * 1024.0);
  settings.maxHoldMs = (int64_t)(std::max<double>(1.0, config.getDouble("max_hold_seconds", settings.maxHoldMs / 1000.0)) * 1000.0);
  settings.copyChunkBytes = (size_t)std::max<int64_t>(4096, config.getInt("copy_chunk_kb", settings.copyChunkBytes / 1024) * 1024);
  return settings;
}

WorldBackup::Settings WorldBackup::settings() {
  auto root = Root::singletonPtr();
  if (!root)
    return Settings();
  auto assets = root->assets();
  if (!assets->assetExists(ConfigPath))
    return Settings();
  return parseSettings(assets->json(ConfigPath));
}

Json WorldBackup::Entry::toJson() const {
  return JsonObject{
    {"path", path},
    {"file", fileName},
    {"worldKey", worldKey},
    {"tag", tag},
    {"time", (double)(timeMs / 1000)},
    {"timeMs", (double)timeMs},
    {"bytes", (double)bytes}
  };
}

Maybe<String> WorldBackup::sanitizeTag(String const& tag) {
  return reduceName(tag, MaxTagLength);
}

Maybe<String> WorldBackup::worldKey(String const& worldFile) {
  String name = File::baseName(worldFile);
  if (!endsWith(name, WorldExtension))
    return {};
  return reduceName(stripSuffix(name, WorldExtension), 128);
}

Maybe<WorldBackup::Entry> WorldBackup::parseFileName(String const& fileName) {
  if (!endsWith(fileName, WorldExtension))
    return {};
  auto parts = stripSuffix(fileName, WorldExtension).split('.');
  if (parts.size() != 3 || parts[0].empty() || parts[1].empty() || parts[2].empty())
    return {};
  for (size_t i = 0; i < 2; ++i) {
    if (reduceName(parts[i], 256) != parts[i])
      return {};
  }
  for (auto c : parts[2].utf8()) {
    if (c < '0' || c > '9')
      return {};
  }
  Entry entry;
  entry.fileName = fileName;
  entry.worldKey = parts[0];
  entry.tag = parts[1];
  entry.timeMs = lexicalCast<int64_t>(parts[2]);
  return entry;
}

String WorldBackup::defaultDirectory() {
  return Root::singleton().toStoragePath(DirectoryName);
}

WorldBackupCommitGatePtr WorldBackup::commitGate(String const& worldFile) {
  String key = gateKey(worldFile);
  MutexLocker locker(s_gateMutex);
  if (auto gate = s_gates.value(key).lock())
    return gate;
  // Forget expired entries now and then.
  if (s_gates.size() > 64) {
    for (auto it = s_gates.begin(); it != s_gates.end();) {
      if (it->second.expired())
        it = s_gates.erase(it);
      else
        ++it;
    }
  }
  auto gate = make_shared<WorldBackupCommitGate>();
  s_gates[key] = gate;
  return gate;
}

void WorldBackup::validateWorldFile(String const& path) {
  try {
    BTreeDatabase db;
    db.setIODevice(File::open(path, IOMode::Read));
    db.open();
    if (db.contentIdentifier() != "World4" || db.keySize() != 5)
      throw WorldBackupException::format("'{}' is not a world database (content '{}')", path, db.contentIdentifier());
    ByteArray metadataKey(5, 0);
    if (!db.contains(metadataKey))
      throw WorldBackupException::format("'{}' has no world metadata", path);
    db.recordCount();
    db.close(true);
  } catch (WorldBackupException const&) {
    throw;
  } catch (std::exception const& e) {
    throw WorldBackupException::format("'{}' is not a readable world database: {}", path, outputException(e, false));
  }
}

String WorldBackup::copyBackup(String const& worldFile, uint64_t bytes, String const& directory, String const& tag,
    WorldBackupCommitGatePtr const& gate, uint64_t sequence, Settings const& settings, function<void()> releaseHold) {
  auto key = worldKey(worldFile);
  auto safeTag = sanitizeTag(tag);
  if (!key || !safeTag) {
    if (releaseHold)
      releaseHold();
    throw WorldBackupException::format("bad world file '{}' or tag '{}'", worldFile, tag);
  }

  String partial;
  try {
    if (!File::isDirectory(directory))
      File::makeDirectoryRecursive(directory);

    int64_t timeMs = Time::millisecondsSinceEpoch();
    String path;
    while (true) {
      path = File::relativeTo(directory, strf("{}.{}.{}{}", *key, *safeTag, timeMs, WorldExtension));
      if (!File::exists(path) && !File::exists(path + PartialSuffix))
        break;
      ++timeMs;
    }
    partial = path + PartialSuffix;

    copyBytes(worldFile, partial, bytes, settings.copyChunkBytes);
    bool consistent = gate->sequence.load() == sequence;
    if (releaseHold)
      releaseHold();
    if (!consistent)
      throw WorldBackupException::format("world '{}' was written to disk during the copy (unloaded or held too long)", worldFile);

    validateWorldFile(partial);
    File::rename(partial, path);
    partial.clear();
    return path;
  } catch (std::exception const& e) {
    if (releaseHold)
      releaseHold();
    if (!partial.empty())
      removeQuietly(partial);
    if (auto backupError = dynamic_cast<WorldBackupException const*>(&e))
      throw *backupError;
    throw WorldBackupException(errorText(e).utf8());
  }
}

List<WorldBackup::Entry> WorldBackup::list(String const& directory, Maybe<String> const& worldKey) {
  List<Entry> entries;
  if (!File::isDirectory(directory))
    return entries;
  for (auto const& p : File::dirList(directory)) {
    if (p.second)
      continue;
    auto entry = parseFileName(p.first);
    if (!entry || (worldKey && entry->worldKey != *worldKey))
      continue;
    entry->path = File::relativeTo(directory, p.first);
    try {
      entry->bytes = File::fileSize(entry->path);
    } catch (std::exception const&) {
      continue;
    }
    entries.append(entry.take());
  }
  entries.sort([](Entry const& a, Entry const& b) {
      if (a.timeMs != b.timeMs)
        return a.timeMs > b.timeMs;
      return b.fileName < a.fileName;
    });
  return entries;
}

StringList WorldBackup::trim(String const& directory, String const& worldKey, String const& keepPath, Settings const& settings) {
  StringList deleted;
  String keepKey = gateKey(keepPath);
  auto drop = [&](Entry const& entry) {
    try {
      File::remove(entry.path);
      deleted.append(entry.path);
      Logger::info("WorldBackup: retention deleted {} ({} bytes)", entry.path, entry.bytes);
    } catch (std::exception const& e) {
      Logger::error("WorldBackup: retention could not delete {}: {}", entry.path, outputException(e, false));
    }
  };

  unsigned kept = 0;
  for (auto const& entry : list(directory, worldKey)) {
    if (gateKey(entry.path) == keepKey || kept < settings.keepPerWorld) {
      ++kept;
      continue;
    }
    drop(entry);
  }

  auto all = list(directory);
  uint64_t total = 0;
  for (auto const& entry : all)
    total += entry.bytes;
  for (size_t i = all.size(); i > 0 && total > settings.maxTotalBytes; --i) {
    auto const& entry = all[i - 1];
    if (gateKey(entry.path) == keepKey)
      continue;
    drop(entry);
    total -= entry.bytes;
  }
  if (total > settings.maxTotalBytes)
    Logger::warn("WorldBackup: {} is larger than the backup limit of {} bytes on its own, kept", keepPath, settings.maxTotalBytes);
  return deleted;
}

WorldBackup::Entry WorldBackup::resolve(String const& directory, String const& path) {
  String name = File::baseName(path);
  auto entry = parseFileName(name);
  if (!entry)
    throw WorldBackupException::format("'{}' is not a world backup name", path);
  String inDirectory = File::relativeTo(directory, name);
  if (path != name && gateKey(path) != gateKey(inDirectory))
    throw WorldBackupException::format("'{}' is not in the backup directory", path);
  if (!File::isFile(inDirectory))
    throw WorldBackupException::format("backup '{}' does not exist", name);
  entry->path = inDirectory;
  entry->bytes = File::fileSize(inDirectory);
  return entry.take();
}

String WorldBackup::restore(String const& worldFile, String const& directory, String const& backupPath) {
  auto key = worldKey(worldFile);
  if (!key)
    throw WorldBackupException::format("'{}' is not a world file", worldFile);
  auto entry = resolve(directory, backupPath);
  if (entry.worldKey != *key)
    throw WorldBackupException::format("backup '{}' belongs to world '{}', not '{}'", entry.fileName, entry.worldKey, *key);

  auto gate = commitGate(worldFile);
  if (gate->openStorages.load() > 0)
    throw WorldBackupException("loaded");
  if (gate->holds.load() > 0)
    throw WorldBackupException("a backup of this world is being copied");

  validateWorldFile(entry.path);

  String temp = worldFile + ".sb2restore" + PartialSuffix;
  String preRestore;
  try {
    copyBytes(entry.path, temp, File::fileSize(entry.path), settings().copyChunkBytes);
    validateWorldFile(temp);

    if (gate->openStorages.load() > 0)
      throw WorldBackupException("loaded");

    if (File::isFile(worldFile)) {
      preRestore = strf("{}.{}.pre_restore", worldFile, Time::millisecondsSinceEpoch());
      File::rename(worldFile, preRestore);
    }
    try {
      File::rename(temp, worldFile);
    } catch (...) {
      if (!preRestore.empty() && !File::exists(worldFile))
        File::rename(preRestore, worldFile);
      throw;
    }
  } catch (std::exception const& e) {
    removeQuietly(temp);
    Logger::error("WorldBackup: restore of {} from {} failed: {}", worldFile, entry.path, outputException(e, false));
    if (auto backupError = dynamic_cast<WorldBackupException const*>(&e))
      throw *backupError;
    throw WorldBackupException(errorText(e).utf8());
  }
  Logger::info("WorldBackup: restored {} from {} (previous file kept as '{}')", worldFile, entry.path, preRestore);
  return preRestore;
}

void WorldBackup::remove(String const& directory, String const& backupPath) {
  auto entry = resolve(directory, backupPath);
  File::remove(entry.path);
  Logger::info("WorldBackup: deleted {}", entry.path);
}

WorldBackup::Handle WorldBackup::start(String const& worldFile, String const& tag, Maybe<String> const& directoryOverride) {
  auto config = settings();
  if (!config.enabled)
    throw WorldBackupException("world backups are disabled (/configs/sb2_world_backup.config)");
  auto key = worldKey(worldFile);
  if (!key)
    throw WorldBackupException::format("'{}' is not a persistent world file", worldFile);
  auto safeTag = sanitizeTag(tag);
  if (!safeTag)
    throw WorldBackupException::format("backup tag '{}' has no usable characters (allowed: a-z 0-9 _ -)", tag);
  if (!File::isFile(worldFile))
    throw WorldBackupException::format("world file '{}' does not exist", worldFile);
  String directory = directoryOverride.value(defaultDirectory());

  auto gate = commitGate(worldFile);
  auto hold = make_shared<HoldGuard>();
  hold->gate = gate;
  hold->acquire();
  uint64_t sequence = gate->sequence.load();
  if (sequence % 2 != 0)
    throw WorldBackupException::format("world '{}' is being written to disk right now, try again", *key);
  uint64_t bytes = (uint64_t)File::fileSize(worldFile);

  auto job = make_shared<Job>();
  Handle handle;
  {
    MutexLocker locker(s_jobMutex);
    reapJobs();
    handle = s_nextHandle++;
    s_jobs[handle] = job;
  }
  Logger::info("WorldBackup: job {} started for {} (tag '{}', {} bytes)", handle, worldFile, *safeTag, bytes);

  int64_t startMs = Time::monotonicMilliseconds();
  auto run = [=]() {
    Status result;
    try {
      result.path = copyBackup(worldFile, bytes, directory, *safeTag, gate, sequence, config, [hold]() { hold->release(); });
      result.state = State::Done;
      Logger::info("WorldBackup: job {} done in {} ms: {} ({} bytes)", handle, Time::monotonicMilliseconds() - startMs, result.path, bytes);
      trim(directory, *key, result.path, config);
    } catch (std::exception const& e) {
      hold->release();
      result.state = State::Failed;
      result.error = errorText(e);
      Logger::warn("WorldBackup: job {} for {} failed (reported to the caller): {}", handle, worldFile, result.error);
    }
    MutexLocker locker(s_jobMutex);
    job->status = result;
    job->finishedAt = Time::monotonicMilliseconds();
    s_jobCondition.broadcast();
  };

  auto thread = Thread::invoke("WorldBackup", run);
  {
    MutexLocker locker(s_jobMutex);
    job->thread = std::move(thread);
  }
  return handle;
}

Maybe<WorldBackup::Status> WorldBackup::status(Handle handle) {
  MutexLocker locker(s_jobMutex);
  reapJobs();
  if (auto job = s_jobs.value(handle))
    return job->status;
  return {};
}

Maybe<WorldBackup::Status> WorldBackup::wait(Handle handle, int64_t timeoutMs) {
  int64_t deadline = Time::monotonicMilliseconds() + timeoutMs;
  MutexLocker locker(s_jobMutex);
  while (true) {
    auto job = s_jobs.value(handle);
    if (!job)
      return {};
    if (job->status.state != State::Pending) {
      reapJobs();
      return job->status;
    }
    int64_t left = deadline - Time::monotonicMilliseconds();
    if (left <= 0)
      return job->status;
    s_jobCondition.wait(s_jobMutex, (unsigned)std::min<int64_t>(left, 100));
  }
}

String WorldBackup::stateName(State state) {
  if (state == State::Done)
    return "done";
  if (state == State::Failed)
    return "failed";
  return "pending";
}

String WorldBackup::errorText(std::exception const& e) {
  std::string text = e.what();
  if (!text.empty() && text[0] == '(') {
    auto close = text.find(") ");
    if (close != std::string::npos)
      text = text.substr(close + 2);
  }
  while (!text.empty() && (text.back() == '\n' || text.back() == ' '))
    text.pop_back();
  return String(text);
}

pair<Maybe<String>, Maybe<String>> WorldBackup::statusForLua(Handle handle) {
  auto s = status(handle);
  if (!s)
    return {Maybe<String>(), String("unknown backup handle")};
  if (s->state == State::Done)
    return {String("done"), s->path};
  if (s->state == State::Failed)
    return {String("failed"), s->error};
  return {String("pending"), Maybe<String>()};
}

}
