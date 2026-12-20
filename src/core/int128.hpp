#pragma once

// 128-bit integers for intermediate products and running sums.
// __int128 is a GCC/Clang extension; __extension__ marks it as deliberate so
// -Wpedantic doesn't flag every use.

#include <array>
#include <cstddef>
#include <string_view>

namespace slipstream::core {

__extension__ using i128 = __int128;

// Writes v in decimal into out (std::format and to_chars don't take __int128).
// Returns the view into out. 40 chars hold any i128 (39 digits) plus the
// sign, so the indexing below can never go out of bounds.
[[nodiscard]] constexpr std::string_view format_i128(i128 v, std::array<char, 40>& out) noexcept {
  std::size_t pos = out.size();
  const bool negative = v < 0;
  // work in the negative range so the minimum value doesn't overflow on negation
  i128 n = negative ? v : -v;
  do {
    const auto digit = static_cast<int>(-(n % 10));
    out[--pos] = static_cast<char>('0' + digit);
    n /= 10;
  } while (n != 0);
  if (negative) {
    out[--pos] = '-';
  }
  return {out.data() + pos, out.size() - pos};
}

}  // namespace slipstream::core
