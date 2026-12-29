#include <gtest/gtest.h>

#include "engine/quote_vwap.hpp"

using namespace slipstream;
using engine::quote_vwap;

namespace {
codec::Quote quote(std::uint32_t bid_qty, std::int64_t bid_px, std::uint32_t ask_qty,
                   std::int64_t ask_px) {
  return codec::Quote{.symbol = *codec::Symbol::from_string("SYNTH1"),
                      .ts_ns = 0,
                      .bid_qty = bid_qty,
                      .bid_px = bid_px,
                      .ask_qty = ask_qty,
                      .ask_px = ask_px};
}
}  // namespace

// The spec's worked example, quote by quote, at x10^8.
TEST(QuoteVwap, MatchesTheSpecExample) {
  // buy 200 @ $20, sell 300 @ $21 -> 20.6 exactly
  EXPECT_EQ(*quote_vwap(quote(200, 200'000, 300, 210'000)), 2'060'000'000);
  // buy 250 @ $22, sell 400 @ $25 -> 23.846153846... -> rounded at the 8th decimal
  EXPECT_EQ(*quote_vwap(quote(250, 220'000, 400, 250'000)), 2'384'615'385);
}

TEST(QuoteVwap, OneSidedQuoteIsThatSidesPrice) {
  EXPECT_EQ(*quote_vwap(quote(0, 100'000, 50, 101'000)), 1'010'000'000);  // ask only
  EXPECT_EQ(*quote_vwap(quote(50, 100'000, 0, 101'000)), 1'000'000'000);  // bid only
}

TEST(QuoteVwap, EmptyQuoteHasNoVwap) {
  EXPECT_EQ(quote_vwap(quote(0, 100'000, 0, 101'000)).error(), engine::QuoteVwapError::EmptyQuote);
}

TEST(QUOTEVwap, ZeroOrNegativePriceHasNoVwap) {
    EXPECT_EQ(quote_vwap(quote(1, -50'000, 1, 100'000)).error(), engine::QuoteVwapError::BadPrice);
    EXPECT_EQ(quote_vwap(quote(1, 100'000, 1, 0)).error(), engine::QuoteVwapError::BadPrice);
    EXPECT_EQ(*quote_vwap(quote(0, 0, 50, 101'000)), 1'010'000'000);
}

TEST(QuoteVwap, HugePricesAreReportedNotWrapped) {
  const auto huge = std::numeric_limits<std::int64_t>::max();
  EXPECT_EQ(quote_vwap(quote(1, huge, 1, huge)).error(), engine::QuoteVwapError::OutOfRange);
}
