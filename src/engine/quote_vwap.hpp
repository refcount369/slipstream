#pragma once

// One quote's VWAP: (bid_qty * bid_px + ask_qty * ask_px) / (bid_qty + ask_qty).
//
// Prices on the wire are fixed point x10^4. The result is kept at x10^8: four
// extra digits, so the one rounding it needs (to nearest, ties to even) is
// worth at most half of 10^-8 dollars, far below a 10^-4 price tick.
//
// A one-sided quote needs no special case: with bid_qty == 0 the formula
// reduces to ask_px. Only a quote with both sides empty has no VWAP.

#include <cstdint>
#include <expected>
#include <limits>

#include "codec/messages.hpp"
#include "core/int128.hpp"
#include "engine/rounding.hpp"

namespace slipstream::engine {

inline constexpr std::int64_t kPxScale = 10'000;             // wire prices
inline constexpr std::int64_t kVwapScale = 100'000'000;      // per-quote VWAPs
inline constexpr std::int64_t kVwapExtra = kVwapScale / kPxScale;

enum class QuoteVwapError : std::uint8_t {
  EmptyQuote,  // both sides have size 0: there is nothing to average
  BadPrice,
  OutOfRange,  // the result doesn't fit in int64 at x10^8 (price above ~$92bn)
};

[[nodiscard]] constexpr std::expected<std::int64_t, QuoteVwapError> quote_vwap(
    const codec::Quote& q) noexcept {
  const i128 qty = i128{q.bid_qty} + i128{q.ask_qty};
  if (qty == 0) {
    return std::unexpected{QuoteVwapError::EmptyQuote};
  }
  if ((q.bid_qty > 0 && q.bid_px <= 0) || (q.ask_qty > 0 && q.ask_px <= 0)) {
      return std::unexpected{QuoteVwapError::BadPrice};
  }
  // worst case ~2 * 2^63 * 2^32 * 10^4, well inside i128
  const i128 notional = i128{q.bid_px} * q.bid_qty + i128{q.ask_px} * q.ask_qty;
  const i128 vwap = div_round_half_even(notional * kVwapExtra, qty);
  if (vwap > std::numeric_limits<std::int64_t>::max() ||
      vwap < std::numeric_limits<std::int64_t>::min()) {
    return std::unexpected{QuoteVwapError::OutOfRange};
  }
  return static_cast<std::int64_t>(vwap);
}

}  // namespace slipstream::engine
