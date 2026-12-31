#include "StarModStorage.hpp"
#include "StarFile.hpp"
#include "StarLogging.hpp"
#include "StarJsonExtra.hpp"
#include "StarTime.hpp"

namespace Star {

// sb2: F34, configurable per-mod limit.
static size_t modStorageLimitFromMiB(Json const& value, String const& what) {
  if (!value.isType(Json::Type::Int) && !value.isType(Json::Type::Float))
    throw JsonException::format("{} must be a number of MiB, not {}", what, value.repr());
  double mib = value.toDouble();
  if (!(mib > 0))
    throw JsonException::format("{} must be more than 0 MiB, not {}", what, value.repr());
  double bytes = mib * 1024.0 * 1024.0;
  if (bytes > (double)ModStorage::HardMaxModDataSize)
    throw JsonException::format("{} must be at most {} MiB, not {}", what, ModStorage::HardMaxModDataSize / (1024 * 1024), value.repr());
  return (size_t)bytes;
}

// sb2: F34, atomic write.  File::overwriteFileWithRename falls back to writing
// the target in place on Windows when the rename fails, which can leave a
// partial file; here a failure leaves the old file as it was and throws, and
// the write is tried again later.  The data is synced to "<file>.new" before
// that replaces "<file>".  (On Windows File::rename moves the old file to
// "<file>.tmp" for a moment first, load() recovers from a crash in between.)
static void writeModStorageFile(String const& text, String const& path) {
  String newPath = path + ".new";
  try {
    auto file = File::open(newPath, IOMode::Write | IOMode::Truncate);
    file->writeFull(text.utf8Ptr(), text.utf8Size());
    file->sync();
    file->close();
    File::rename(newPath, path);
  } catch (...) {
    try {
      if (File::isFile(newPath))
        File::remove(newPath);
    } catch (...) {}
    throw;
  }
}

ModStorage::Limits ModStorage::Limits::fromConfig(Json const& limitMiB, Json const& overridesMiB) {
  Limits limits;
  if (!limitMiB.isNull())
    limits.defaultLimit = modStorageLimitFromMiB(limitMiB, "sb2ModStorageLimitMiB");
  if (!overridesMiB.isNull()) {
    if (!overridesMiB.isType(Json::Type::Object))
      throw JsonException::format("sb2ModStorageLimitOverridesMiB must be an object of mod name -> MiB, not {}", overridesMiB.repr());
    for (auto const& p : overridesMiB.iterateObject())
      limits.overrides[p.first] = modStorageLimitFromMiB(p.second, strf("sb2ModStorageLimitOverridesMiB.{}", p.first));
  }
  return limits;
}

ModStorage::ModStorage(String storageDirectory) : ModStorage(std::move(storageDirectory), Limits()) {}

ModStorage::ModStorage(String storageDirectory, Limits limits)
  : Thread("ModStorage"), m_limits(std::move(limits)), m_directory(std::move(storageDirectory)) {
  start();
}

ModStorage::~ModStorage() {
  {
    MutexLocker locker(m_mutex);
    m_stop = true;
    m_wake.signal();
  }
  join();
  writeDirty();
}

Json ModStorage::get(String const& mod, String const& key) {
  MutexLocker locker(m_mutex);
  return load(mod).data.value(key, Json());
}

void ModStorage::set(String const& mod, String const& key, Json const& value) {
  MutexLocker locker(m_mutex);
  auto& mdata = load(mod);

  auto previousSize = mdata.sizes.maybe(key);
  if (value.isNull()) {
    if (!previousSize)
      return;
    mdata.totalSize -= *previousSize;
    mdata.sizes.erase(key);
    mdata.data.erase(key);
  } else {
    if (auto previous = mdata.data.maybe(key); previous && *previous == value)
      return;

    // The key and its separators are counted too.
    size_t size = value.repr().utf8Size() + key.utf8Size() + 4;
    size_t maxSize = limit(mod);
    if (mdata.totalSize - previousSize.value(0) + size > maxSize)
      throw JsonException::format("Mod storage of '{}' would exceed {} bytes ({} used, key '{}' needs {})",
          mod, maxSize, mdata.totalSize, key, size);

    mdata.totalSize = mdata.totalSize - previousSize.value(0) + size;
    mdata.sizes[key] = size;
    mdata.data.set(key, value);
  }

  markDirty(mdata);
}

JsonArray ModStorage::keys(String const& mod) {
  MutexLocker locker(m_mutex);
  JsonArray result;
  for (auto const& p : load(mod).data)
    result.append(p.first);
  return result;
}

void ModStorage::clear(String const& mod) {
  MutexLocker locker(m_mutex);
  auto& mdata = load(mod);
  if (mdata.data.empty())
    return;
  mdata.data.clear();
  mdata.sizes.clear();
  mdata.totalSize = 0;
  markDirty(mdata);
}

size_t ModStorage::limit(String const& mod) const {
  // m_limits never changes after construction, so this needs no lock.
  return m_limits.overrides.value(mod, m_limits.defaultLimit);
}

size_t ModStorage::usage(String const& mod) {
  MutexLocker locker(m_mutex);
  return load(mod).totalSize;
}

void ModStorage::flush() {
  writeDirty();
}

void ModStorage::markDirty(ModData& mdata) {
  mdata.dirty = true;
  if (!m_pending) {
    m_pending = true;
    m_wake.signal();
  }
}

ModStorage::ModData& ModStorage::load(String const& mod) {
  auto i = m_mods.find(mod);
  if (i != m_mods.end())
    return i->second;

  ModData mdata;
  String path = filePath(mod);
  // sb2: a crash in the middle of replacing the file can leave it missing
  // with the complete new data in "<file>.new" or the old data in
  // "<file>.tmp" (see writeModStorageFile), never lose either.
  if (!File::isFile(path)) {
    for (String const& leftover : {path + ".new", path + ".tmp"}) {
      if (File::isFile(leftover)) {
        Logger::warn("Mod storage '{}' is missing, restoring it from '{}'", path, leftover);
        File::rename(leftover, path);
        break;
      }
    }
  }
  if (File::isFile(path)) {
    try {
      mdata.data = Json::parseJson(File::readFileString(path)).toObject();
    } catch (StarException const& e) {
      // sb2: never let the next write replace an unreadable file with an empty
      // one, keep it next to the new file so it can be looked at or restored.
      String kept = strf("{}.corrupt-{}", path, Time::millisecondsSinceEpoch());
      try {
        File::rename(path, kept);
      } catch (StarException const& renameError) {
        // If it cannot even be moved away, writing over it would lose it.
        throw StarException::format("Could not read mod storage '{}' ({}) nor move it to '{}' ({})",
            path, outputException(e, false), kept, outputException(renameError, false));
      }
      Logger::error("Could not read mod storage '{}', starting empty, the old file is kept as '{}': {}",
          path, kept, outputException(e, false));
      mdata.data = JsonObject();
    }
  }
  for (auto const& p : mdata.data) {
    size_t size = p.second.repr().utf8Size() + p.first.utf8Size() + 4;
    mdata.sizes[p.first] = size;
    mdata.totalSize += size;
  }
  return m_mods.emplace(mod, std::move(mdata)).first->second;
}

void ModStorage::run() {
  MutexLocker locker(m_mutex);
  while (!m_stop) {
    if (!m_pending) {
      m_wake.wait(m_mutex);
      continue;
    }

    // Changes are signalled only when nothing is pending, so this wait ends at the
    // delay (or on stop), and changes in the meantime go into the same write.
    m_wake.wait(m_mutex, WriteDelayMillis);
    if (m_stop)
      break;

    m_pending = false;
    locker.unlock();
    writeDirty();
    locker.lock();
  }
}

void ModStorage::writeDirty() {
  // sb2: only take a copy of the top level object under the lock (its values
  // are shared, immutable Json), and serialize as well as write outside of it,
  // so a large mod's write does not stall the get / set of the main thread.
  List<pair<String, Json>> pending;
  {
    MutexLocker locker(m_mutex);
    for (auto& p : m_mods) {
      if (p.second.dirty) {
        p.second.dirty = false;
        pending.append({p.first, Json(p.second.data)});
      }
    }
  }

  for (auto const& p : pending) {
    try {
      int64_t start = Time::monotonicMilliseconds();
      String text = p.second.repr();
      if (!File::isDirectory(m_directory))
        File::makeDirectory(m_directory);
      // Written to "<file>.new" and renamed over the old file, never partial.
      writeModStorageFile(text, filePath(p.first));
      int64_t took = Time::monotonicMilliseconds() - start;
      if (took > 250)
        Logger::warn("Writing mod storage of '{}' ({} bytes) took {} ms", p.first, text.utf8Size(), took);
    } catch (StarException const& e) {
      Logger::error("Could not write mod storage of '{}', will retry: {}", p.first, outputException(e, false));
      // sb2: keep the change pending instead of dropping it.
      MutexLocker locker(m_mutex);
      if (auto mdata = m_mods.ptr(p.first))
        markDirty(*mdata);
    }
  }
}

String ModStorage::filePath(String const& mod) const {
  // The mod id comes from pak metadata, so never let it act as a path. Every
  // other byte is escaped as %XX, so different ids never share a file.
  std::string safe;
  for (unsigned char c : mod.utf8()) {
    if ((isalnum(c) && c < 128) || c == '-' || c == '_')
      safe.push_back((char)c);
    else
      safe += strf("%{:02X}", (unsigned)c);
  }
  if (safe.empty())
    safe = "%";
  return File::relativeTo(m_directory, String(safe) + ".json");
}

}
