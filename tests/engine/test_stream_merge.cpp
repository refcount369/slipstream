#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <random>
#include <utility>
#include <vector>

#include "engine/stream_merge.hpp"

using namespace slipstream;
using engine::StreamMerge;
using Next = StreamMerge::Next;

namespace {
codec::Quote quote(std::uint64_t ts) {
  codec::Quote q{};
  q.ts_ns = ts;
  return q;
}
codec::Trade trade(std::uint64_t ts) {
  codec::Trade t{};
  t.ts_ns = ts;
  return t;
}
}

TEST(StreamMerge, QuoteGoesOnceTradesHaveReachedIt) {
  StreamMerge m;
  m.hold(quote(100));
  m.trades_reached(99);
  EXPECT_EQ(m.next(), Next::Wait);
  m.trades_reached(100);
  EXPECT_EQ(m.next(), Next::Quote);
}

TEST(StreamMerge, TradeWaitsUntilQuotesArePastIt) {
  StreamMerge m;
  m.hold(trade(100));
  m.quotes_reached(100);
  EXPECT_EQ(m.next(), Next::Wait);    // another quote at 100 could still come
  m.quotes_reached(101);
  EXPECT_EQ(m.next(), Next::Trade);
}

TEST(StreamMerge, QuoteGoesFirstOnATie) {
  StreamMerge m;
  m.hold(trade(100));
  m.hold(quote(100));
  EXPECT_EQ(m.next(), Next::Quote);
}

TEST(StreamMerge, AFinishedStreamHoldsNothingBack) {
  StreamMerge m;
  m.hold(trade(100));
  EXPECT_EQ(m.next(), Next::Wait);
  m.quotes_done();
  EXPECT_EQ(m.next(), Next::Trade);
}

TEST(StreamMerge, LateEventIsFlaggedAndDoesNotMoveStreamBack) {
  StreamMerge m;
  m.quotes_reached(200);
  m.hold(quote(150));
  m.hold(trade(180));
  ASSERT_EQ(m.next(), Next::Quote);
  EXPECT_TRUE(m.take_quote().late);
  EXPECT_FALSE(m.holds_quote());
  EXPECT_EQ(m.next(), Next::Trade);   // quotes are still at 200
  EXPECT_FALSE(m.take_trade().late);
}

// however the two streams interleave on arrival, the output is always the same:
// sorted by timestamp, quotes come first on ties
TEST(StreamMerge, OutputDoesNotDependOnArrivalOrder) {
  std::mt19937_64 rng{7};
  for (int round = 0; round < 500; ++round) {
    std::vector<std::uint64_t> quotes(50);
    std::vector<std::uint64_t> trades(20);
    for (auto* stream : {&quotes, &trades}) {
      for (auto& ts : *stream) {
        ts = rng() % 60;      //    small range, so plenty of ties
      }
      std::ranges::sort(*stream);
    }

    using Event = std::pair<std::uint64_t, int>;    // timestamp then 0=quote, 1=trade
    std::vector<Event> expected;
    for (const auto ts : quotes) {
      expected.emplace_back(ts, 0);
    }
    for (const auto ts : trades) {
      expected.emplace_back(ts, 1);
    }
    std::ranges::sort(expected);

    StreamMerge m;
    std::vector<Event> got;
    std::size_t q = 0;
    std::size_t t = 0;
    while (got.size() < expected.size()) {
      if (rng() % 2 == 0) {   // something arrives on quote stream..
        if (q == quotes.size()) {
        m.quotes_done();
      } else if (!m.holds_quote()) {
        m.hold(quote(quotes[q++]));
      }
    } else {    // something arrives on trade stream
      if (t == trades.size()) {
        m.trades_done();
      } else if (!m.holds_trade()) {
        m.hold(trade(trades[t++]));
      }
    }
    for (auto next = m.next(); next != Next::Wait; next = m.next()) {
      if (next == Next::Quote) {
        got.emplace_back(m.take_quote().event.ts_ns, 0);
      } else {
        got.emplace_back(m.take_trade().event.ts_ns, 1);
      }
    }
  }
  ASSERT_EQ(got, expected) << "round " << round;
}
}
