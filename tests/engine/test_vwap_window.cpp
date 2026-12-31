#include <gtest/gtest.h>

#include <deque>
#include <map>
#include <random>

#include "engine/vwap_window.hpp"

using slipstream::core::i128;
using slipstream::engine::VwapWindow;

using Window = VwapWindow<8>;

TEST(VwapWindow, EmptyHasNoAverage) {
  const Window w{1000};
  EXPECT_EQ(w.count(), 0u);
  EXPECT_FALSE(w.average_px().has_value());
}

// The spec's example end to end: two quotes, equal-weight mean, $22.22.
TEST(VwapWindow, SpecExampleAverage) {
  Window w{300'000'000'000};  // 5 minutes
  ASSERT_EQ(w.add(1, 2'060'000'000), Window::AddResult::Added);
  ASSERT_EQ(w.add(2, 2'384'615'385), Window::AddResult::Added);
  EXPECT_EQ(*w.average_px(), 222231);  // $22.2231, which the spec shows as $22.22
}

// ts < now - window: an entry exactly one window old stays; one nanosecond
// older goes.
TEST(VwapWindow, EvictionBoundaryIsStrict) {
  Window w{1000};
  ASSERT_EQ(w.add(0, 10), Window::AddResult::Added);
  EXPECT_FALSE(w.expired(0, 1000));
  EXPECT_TRUE(w.expired(0, 1001));
  EXPECT_EQ(w.evict(1000), 0u);
  EXPECT_EQ(w.count(), 1u);
  EXPECT_EQ(w.evict(1001), 1u);
  EXPECT_EQ(w.count(), 0u);
  EXPECT_EQ(w.sum(), 0);
}

TEST(VwapWindow, FullWindowRefusesAndRecoversAfterEviction) {
  Window w{1000};
  for (std::uint64_t i = 0; i < Window::capacity(); ++i) {
    ASSERT_EQ(w.add(i, 1), Window::AddResult::Added);
  }
  EXPECT_EQ(w.add(8, 1), Window::AddResult::Full);
  EXPECT_EQ(w.count(), Window::capacity());  // nothing was overwritten
  EXPECT_EQ(w.sum(), 8);
  EXPECT_EQ(w.evict(1001), 1u);
  EXPECT_EQ(w.add(1001, 1), Window::AddResult::Added);
}

// The running sum never drifts: after thousands of adds and evictions that
// wrap the ring many times, it equals a fresh recomputation exactly.
TEST(VwapWindow, RunningSumStaysExactUnderChurn) {
  VwapWindow<64> w{50};
  std::deque<std::pair<std::uint64_t, std::int64_t>> reference;
  std::mt19937_64 rng{42};
  std::uint64_t now = 0;

  for (int i = 0; i < 20'000; ++i) {
    now += rng() % 10;
    w.evict(now);
    while (!reference.empty() && reference.front().first + 50 < now) {
      reference.pop_front();
    }
    const auto v = static_cast<std::int64_t>(rng() % 200'000'000'000) - 100'000'000'000;
    if (w.add(now, v) == VwapWindow<64>::AddResult::Added) {
      reference.emplace_back(now, v);
    }

    i128 expected = 0;
    for (const auto& [ts, val] : reference) {
      expected += val;
    }
    ASSERT_EQ(w.count(), reference.size()) << "step " << i;
    ASSERT_TRUE(w.sum() == expected) << "step " << i;
  }
}

// without sorting, the late entry would hide behind the one stamped 500
TEST(VwapWindow, LateEntryLeavesOnTime) {
  Window w{1000};
  ASSERT_EQ(w.add(500, 10), Window::AddResult::Added);
  ASSERT_EQ(w.add(300, 1), Window::AddResult::Added);      // 200 ns late
  EXPECT_EQ(w.sum(), 11);
  EXPECT_EQ(w.evict(1301), 1u);                           // 300 has expired 500 hasn't
  EXPECT_EQ(w.sum(), 10);
}

// late entries of any age, with the ring wrapping: after each eviction
// only the entires in the window remain
TEST(VwapWindow, LateEntriesStayExactUnderChurn) {
  VwapWindow<64> w{100};
  std::multimap<std::uint64_t, std::int64_t> reference;
  std::mt19937_64 rng{7};       // mersonne twister pseudo random number
  std::uint64_t now = 1000;

  for (int i = 0; i < 20'000; ++i) {
    now += rng() % 10;
    w.evict(now);
    reference.erase(reference.begin(), reference.lower_bound(now - 100));
    const std::uint64_t ts = now - rng() % 100;           // up to 99 ns late
    const auto v = static_cast<std::int64_t>(rng() % 1'000'000);
    if (w.add(ts, v) == VwapWindow<64>::AddResult::Added) {
      reference.emplace(ts, v);
    }

    i128 expected = 0;
    for (const auto& [t, val] : reference) {
      expected += val;
    }
    ASSERT_EQ(w.count(), reference.size()) << "step " << i;
    ASSERT_TRUE(w.sum() == expected) << "step " << i;
  }
}

TEST(VwapWindow, AverageRoundsHalfToEven) {
  Window w{1000};
  ASSERT_EQ(w.add(0, 25'000), Window::AddResult::Added);  // 2.5 at x10^4 -> 2
  EXPECT_EQ(*w.average_px(), 2);
  ASSERT_EQ(w.add(0, 10'000), Window::AddResult::Added);  // mean 1.75 -> 2
  EXPECT_EQ(*w.average_px(), 2);
}
