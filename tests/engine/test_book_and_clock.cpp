#include <gtest/gtest.h>

#include "engine/feed_clock.hpp"
#include "engine/l1_book.hpp"

using namespace slipstream;
using engine::BookState;

namespace {
codec::Quote quote(std::uint32_t bq, std::int64_t bp, std::uint32_t aq, std::int64_t ap) {
  return codec::Quote{.symbol = *codec::Symbol::from_string("SYNTH1"),
                      .ts_ns = 0,
                      .bid_qty = bq,
                      .bid_px = bp,
                      .ask_qty = aq,
                      .ask_px = ap};
}
}  // namespace

TEST(L1Book, EachQuoteReplacesTheBookAndIsClassified) {
  engine::L1Book book;
  EXPECT_EQ(book.state(), BookState::Empty);

  book.update(quote(10, 100, 10, 101));
  EXPECT_EQ(book.state(), BookState::Valid);
  EXPECT_EQ(book.top()->bid_px, 100);

  book.update(quote(0, 100, 10, 101));
  EXPECT_EQ(book.state(), BookState::OneSided);
  book.update(quote(10, 101, 10, 101));
  EXPECT_EQ(book.state(), BookState::Locked);
  book.update(quote(10, 102, 10, 101));
  EXPECT_EQ(book.state(), BookState::Crossed);
  EXPECT_EQ(book.top()->bid_px, 102);  // stored, not rejected
}

TEST(L1Book, ZeroOrNegativePriceOnASideWithSizeIsBad) {
    engine::L1Book book;
    book.update(quote(10, -5, 10, 10));
    EXPECT_EQ(book.state(), BookState::BadPrice);
    book.update(quote(10, 100, 10, 0));
    EXPECT_EQ(book.state(), BookState::BadPrice);
    book.update(quote(0, 0, 10, 101));  // an empty side's price doesnt matter
    EXPECT_EQ(book.state(), BookState::OneSided);
}

TEST(L1Book, OlderQuoteDoesNotReplaceANewerOne) {
  engine::L1Book book;
  auto newer = quote(10, 100, 10, 101);
  newer.ts_ns = 200;
  auto older = quote(10, 90, 10, 91);
  older.ts_ns = 100;

  book.update(newer);
  book.update(older);
  EXPECT_EQ(book.top()->bid_px, 100);
  
  older.ts_ns = 200;
  book.update(older);
  EXPECT_EQ(book.top()->bid_px, 90);
}

TEST(FeedClock, NeverMovesBackwardsAndCountsRegressions) {
  engine::FeedClock clock;
  EXPECT_EQ(clock.observe(100), 100u);
  EXPECT_EQ(clock.observe(90), 100u);  // late arrival: processed, clock holds
  EXPECT_EQ(clock.observe(100), 100u); // equal is not a regression
  EXPECT_EQ(clock.observe(150), 150u);
  EXPECT_EQ(clock.regressions(), 1u);
}
