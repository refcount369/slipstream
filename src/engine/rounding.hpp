#pragma once

// Integer division rounded to nearest, ties to even ("banker's rounding").
//
// Why ties-to-even: the VWAP window sums thousands of rounded values. Rounding
// ties away from zero would push every tie the same way and bias the sum;
// ties-to-even sends half of them up and half down.

#include <cassert>

#include "core/int128.hpp"

namespace slipstream::engine {

using core::i128;

// n / d rounded to nearest, ties to even. d must be > 0.
[[nodiscard]] constexpr i128 div_round_half_even(i128 n, i128 d) noexcept {
  assert(d > 0);
  const i128 q = n / d;  // C++ truncates toward zero
  const i128 r = n % d;  // same sign as n
  const i128 twice = (r < 0 ? -r : r) * 2;
  if (twice < d) {
    return q;
  }
  const i128 away = n < 0 ? q - 1 : q + 1;
  if (twice > d) {
    return away;
  }
  return (q % 2 == 0) ? q : away;  // exact tie: pick the even neighbour
}

}  // namespace slipstream::engine
