#pragma once

#include "StarString.hpp"
#include "StarMaybe.hpp"
#include "StarException.hpp"
#include "StarJson.hpp"

namespace Star {

STAR_EXCEPTION(WorldBackupException, StarException);

STAR_STRUCT(WorldBackupCommitGate);

// sb2 F66: shared between every WorldStorage that has a given world file open
// and every backup / restore of that file.  A world database only changes its
// file in BTreeDatabase::commit (uncommitted writes stay in memory, growing
// the file only appends zeroed blocks), so a byte copy of the file taken
// between two commits is a consistent database.  While a backup holds the
// gate, WorldStorage::sync() keeps syncing sectors but defers the commit (at
// most maxHoldMs).  Commits that still happen (world destruction) bump
// `sequence` before and after writing, so a copy that overlapped one is
// detected and thrown away.
struct WorldBackupCommitGate {
  // Odd while a commit is writing the file.
  std::atomic<uint64_t> sequence{0};
  // Number of backups currently copying the file.
  std::atomic<int> holds{0};
  // Time (Time::monotonicMilliseconds) the first current hold started.
  std::atomic<int64_t> holdStartMs{0};
  // Number of live WorldStorage objects using the file (world loaded).
  std::atomic<int> openStorages{0};
};

STAR_CLASS(IODevice);

// sb2 F66: the link of one WorldStorage to the commit gate of its file.
// Attaches only to ".world" files; inert otherwise.
class WorldBackupStorageLink {
public:
  WorldBackupStorageLink() = default;
  WorldBackupStorageLink(WorldBackupStorageLink const&) = delete;
  WorldBackupStorageLink& operator=(WorldBackupStorageLink const&) = delete;
  ~WorldBackupStorageLink();

  void attach(IODevicePtr const& device);
  Maybe<String> const& file() const;
  // True while a backup is copying the file (and has not held it longer than
  // the configured maximum): the caller skips its commit.
  bool commitDeferred();
  // Runs a commit (or close) of the database, marking it in the gate.
  void commit(function<void()> const& commitFunction);

private:
  WorldBackupCommitGatePtr m_gate;
  Maybe<String> m_file;
  int64_t m_maxHoldMs = 60000;
  bool m_deferLogged = false;
};

namespace WorldBackup {
  // Directory under the storage directory that holds every backup.
  extern char const* const DirectoryName;
  // Longest sanitized tag.
  size_t const MaxTagLength = 32;

  // /configs/sb2_world_backup.config, defaults when the asset is missing.
  struct Settings {
    bool enabled = true;
    // Backups beyond this many per world are deleted, oldest first.
    unsigned keepPerWorld = 5;
    // All backups together; oldest are deleted (never the newest one).
    uint64_t maxTotalBytes = 1024ull * 1024 * 1024;
    // A world defers its commits for at most this long for one backup.
    int64_t maxHoldMs = 60000;
    size_t copyChunkBytes = 1024 * 1024;
  };
  Settings settings();
  Settings parseSettings(Json const& config);

  // One backup file: <worldKey>.<tag>.<timeMs>.world in the backup directory.
  struct Entry {
    String path;
    String fileName;
    String worldKey;
    String tag;
    int64_t timeMs = 0;
    uint64_t bytes = 0;

    Json toJson() const;
  };

  // Lowercases, keeps [a-z0-9_-], replaces anything else with '_', cuts to
  // MaxTagLength.  Nothing if no letter or digit is left.
  Maybe<String> sanitizeTag(String const& tag);
  // Key of a world file (its file name without ".world", reduced to
  // [a-z0-9_-]).  Nothing if the file is not a ".world" file.
  Maybe<String> worldKey(String const& worldFile);
  Maybe<Entry> parseFileName(String const& fileName);

  // <storage>/sb2_backups
  String defaultDirectory();

  WorldBackupCommitGatePtr commitGate(String const& worldFile);

  // Throws WorldBackupException unless path is a readable world database.
  void validateWorldFile(String const& path);

  // Synchronous part of a backup, normally run on a job thread.  Copies the
  // first `bytes` bytes of worldFile into the backup directory through a
  // ".partial" file, checks that the gate sequence is still `sequence`,
  // validates and renames.  Calls releaseHold right after the copy.  Leaves
  // nothing behind on failure.  Returns the backup path.
  String copyBackup(String const& worldFile, uint64_t bytes, String const& directory, String const& tag,
      WorldBackupCommitGatePtr const& gate, uint64_t sequence, Settings const& settings, function<void()> releaseHold);

  // Backups in the directory (all worlds, or one world key), newest first.
  List<Entry> list(String const& directory, Maybe<String> const& worldKey = {});
  // Applies keepPerWorld (for worldKey) and maxTotalBytes; never deletes
  // keepPath.  Returns the deleted paths.
  StringList trim(String const& directory, String const& worldKey, String const& keepPath, Settings const& settings);

  // Resolves a backup given as a file name or a path inside the directory.
  // Throws for anything else (other directory, not a backup name, missing).
  Entry resolve(String const& directory, String const& path);

  // Replaces worldFile with the backup.  Refused ("loaded") while a
  // WorldStorage has the file open, and while a backup of it is copying.
  // The backup must belong to the same world key.  The old file, if any, is
  // kept as <worldFile>.<timeMs>.pre_restore; returns that path (empty if
  // there was no file).  The backup itself is kept.
  String restore(String const& worldFile, String const& directory, String const& backupPath);

  // Deletes one backup (only files inside the directory that parse as backups).
  void remove(String const& directory, String const& backupPath);

  // Asynchronous backups.
  typedef uint64_t Handle;
  enum class State { Pending, Done, Failed };
  struct Status {
    State state = State::Pending;
    String path;
    String error;
  };

  // Starts a backup of worldFile.  The file must not have uncommitted changes
  // that matter: a loaded world calls WorldServer::sync() right before (same
  // thread), an unloaded world is already committed.  Throws
  // WorldBackupException when it cannot start (bad tag, not a .world file,
  // missing file, disabled, a commit is writing the file right now).
  Handle start(String const& worldFile, String const& tag, Maybe<String> const& directory = {});
  Maybe<Status> status(Handle handle);
  // Waits until the job is no longer pending (tests, command line).
  Maybe<Status> wait(Handle handle, int64_t timeoutMs);
  String stateName(State state);
  // Exception text without the "(Type) " prefix, for Lua and job status.
  String errorText(std::exception const& e);
  // For Lua: ("pending", nil), ("done", path), ("failed", error), or
  // (nil, "unknown backup handle").
  pair<Maybe<String>, Maybe<String>> statusForLua(Handle handle);
}

}
