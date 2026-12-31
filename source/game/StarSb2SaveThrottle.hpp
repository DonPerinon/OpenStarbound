#pragma once

#include "StarMaybe.hpp"

namespace Star {

// sb2: F42 throttle for forced player saves (player.saveToDisk()).
//
// Scripts may ask for the player file to be written right away (for example
// after moving pixels into an outbox). Forced saves are limited to one per
// minimum interval; requests inside the window coalesce into a single save at
// the end of the window. Any save (forced or the periodic storage save)
// satisfies a pending request, because it writes the current player state.
// Pure value type, no assets or clock, so it can be unit tested
// (source/test/sb2_save_throttle_test.cpp). Internal, not a mod API.
class Sb2SaveThrottle {
public:
  static int64_t const DefaultMinIntervalMs = 2000;

  explicit Sb2SaveThrottle(int64_t minIntervalMs = DefaultMinIntervalMs)
    : m_minInterval(minIntervalMs) {}

  // Requests a forced save at time `now` (milliseconds, monotonic). Returns
  // the time at which the save is due: `now` when the window is open, else
  // the end of the window. A request while one is pending keeps the earlier
  // due time (coalescing).
  int64_t request(int64_t now) {
    int64_t due = now;
    if (m_lastForcedSave && *m_lastForcedSave + m_minInterval > now)
      due = *m_lastForcedSave + m_minInterval;
    if (!m_pending || due < *m_pending)
      m_pending = due;
    return *m_pending;
  }

  // True when a requested save should run at time `now`.
  bool due(int64_t now) const {
    return m_pending && *m_pending <= now;
  }

  Maybe<int64_t> pending() const {
    return m_pending;
  }

  // Records that the player was saved at `now`. `forced` marks a save that
  // ran because of a request; only those count toward the interval.
  void markSaved(int64_t now, bool forced) {
    m_pending.reset();
    if (forced)
      m_lastForcedSave = now;
  }

  int64_t minInterval() const {
    return m_minInterval;
  }

private:
  int64_t m_minInterval;
  Maybe<int64_t> m_lastForcedSave;
  Maybe<int64_t> m_pending;
};

}
