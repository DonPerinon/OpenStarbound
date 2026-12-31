// sb2: F42 throttle for player.saveToDisk() (StarSb2SaveThrottle.hpp).
#include "StarSb2SaveThrottle.hpp"

#include "gtest/gtest.h"

using namespace Star;

TEST(Sb2SaveThrottleTest, FirstRequestIsDueImmediately) {
  Sb2SaveThrottle throttle(2000);
  EXPECT_FALSE(throttle.due(0));
  EXPECT_EQ(throttle.request(5000), 5000);
  EXPECT_TRUE(throttle.due(5000));
  throttle.markSaved(5000, true);
  EXPECT_FALSE(throttle.pending());
  EXPECT_FALSE(throttle.due(6000));
}

TEST(Sb2SaveThrottleTest, RequestsInsideWindowCoalesceAtWindowEnd) {
  Sb2SaveThrottle throttle(2000);
  throttle.request(1000);
  throttle.markSaved(1000, true);
  EXPECT_EQ(throttle.request(1200), 3000);
  EXPECT_EQ(throttle.request(1500), 3000);
  EXPECT_EQ(throttle.request(2999), 3000);
  EXPECT_FALSE(throttle.due(2999));
  EXPECT_TRUE(throttle.due(3000));
  throttle.markSaved(3000, true);
  EXPECT_FALSE(throttle.pending());
  // The next window starts at the coalesced save.
  EXPECT_EQ(throttle.request(4000), 5000);
  EXPECT_EQ(throttle.request(6000), 5000);
}

TEST(Sb2SaveThrottleTest, RequestAfterWindowIsImmediate) {
  Sb2SaveThrottle throttle(2000);
  throttle.request(0);
  throttle.markSaved(0, true);
  EXPECT_EQ(throttle.request(2000), 2000);
  throttle.markSaved(2000, true);
  EXPECT_EQ(throttle.request(9000), 9000);
}

TEST(Sb2SaveThrottleTest, PeriodicSaveSatisfiesPendingButDoesNotThrottle) {
  Sb2SaveThrottle throttle(2000);
  throttle.request(0);
  throttle.markSaved(0, true);
  EXPECT_EQ(throttle.request(500), 2000);
  // The periodic save at 800 writes the current state: the request is done.
  throttle.markSaved(800, false);
  EXPECT_FALSE(throttle.pending());
  EXPECT_FALSE(throttle.due(2000));
  // A periodic save does not open a new window: the forced window still ends at 2000.
  EXPECT_EQ(throttle.request(900), 2000);
  throttle.markSaved(2000, true);
  Sb2SaveThrottle fresh(2000);
  fresh.markSaved(100, false);
  EXPECT_EQ(fresh.request(150), 150);
}

TEST(Sb2SaveThrottleTest, DefaultIntervalIsTwoSeconds) {
  Sb2SaveThrottle throttle;
  EXPECT_EQ(throttle.minInterval(), 2000);
}
