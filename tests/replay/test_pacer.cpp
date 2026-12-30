#include <gtest/gtest.h>

#include <chrono>

#include "replay/pacer.hpp"

using slipstream::replay::Pacer;
using namespace std::chrono_literals;

TEST(Pacer, DueTimeIsOffsetFromFirstRow) {
  const auto start = Pacer::clock::time_point{} + 1h;
  const Pacer p{1'000'000'000, 1, start};
  EXPECT_EQ(p.due(1'000'000'000), start);
  EXPECT_EQ(p.due(1'300'000'000), start + 300ms);  // the spec's 300 ms example
}

TEST(Pacer, SpeedDividesTheGaps) {
  const auto start = Pacer::clock::time_point{} + 1h;
  const Pacer p{0, 10, start};
  EXPECT_EQ(p.due(1'000'000'000), start + 100ms);
}

TEST(Pacer, SpeedZeroAndEarlyRowsAreDueImmediately) {
  const auto start = Pacer::clock::time_point{} + 1h;
  EXPECT_EQ((Pacer{0, 0, start}.due(5'000'000'000)), start);
  EXPECT_EQ((Pacer{1'000, 1, start}.due(500)), start);  // earlier than first row
}

TEST(Pacer,FeedTimeIsTheInverseOfDue) {
  const auto start = Pacer::clock::time_point{} + 1h;
  const Pacer p{1'000, 10, start};
  EXPECT_EQ(p.feed_time(start - 1ms), 1'000u); // not started yet
  EXPECT_EQ(p.feed_time(start + 5ms), 50'001'000u);
  EXPECT_EQ(p.due(p.feed_time(start + 5ms)), start + 5ms);
}

